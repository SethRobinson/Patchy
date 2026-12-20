#include "formats/animation_timing.hpp"
#include "ui/image_save_options_dialog.hpp"

#include "ui/image_save_option_keys.hpp"

#include "formats/jxr_document_io.hpp"
#include "formats/dds_document_io.hpp"
#include "formats/rttex_document_io.hpp"
#include "ui/app_settings.hpp"
#include "ui/color_panel.hpp"
#include "core/palette_presets.hpp"
#include "ui/localization.hpp"
#include "ui/palette_panel.hpp"
#include "ui/dialog_utils.hpp"
#include "ui/theme_qss.hpp"
#include "ui/title_button_group_box.hpp"
#include "ui/measurement_units.hpp"
#include "ui/palette_swatches.hpp"
#include "ui/pdf_export.hpp"
#include "ui/web_export.hpp"

#include <QAbstractButton>
#include <QBrush>
#include <QButtonGroup>
#include <QCheckBox>
#include <QColor>
#include <QComboBox>
#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QEvent>
#include <QFormLayout>
#include <QGroupBox>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QRadioButton>
#include <QResizeEvent>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QScopeGuard>
#include <QSettings>
#include <QSignalBlocker>
#include <QSize>
#include <QSlider>
#include <QSpinBox>
#include <QStandardItemModel>
#include <QStyle>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <exception>
#include <functional>
#include <optional>
#include <utility>
#include <vector>

namespace patchy::ui {

namespace {

constexpr int kDefaultJpegQuality = 95;
// The Quality fields with their - and + buttons: room for "100 %" beside the buttons.
constexpr int kQualitySpinWithButtonsWidth = 112;

bool is_pdf_extension(const QString& extension) {
  return normalized_save_extension(extension) == QStringLiteral("pdf");
}

bool bmp_encoding_is_indexed(bmp::BmpEncoding encoding) {
  return encoding == bmp::BmpEncoding::Indexed8 || encoding == bmp::BmpEncoding::Indexed4 ||
         encoding == bmp::BmpEncoding::Indexed2;
}

bool bmp_encoding_accepts_palette_file(bmp::BmpEncoding encoding) {
  return encoding == bmp::BmpEncoding::Indexed8 || encoding == bmp::BmpEncoding::Indexed4;
}

QVBoxLayout* create_options_dialog_chrome(QDialog& dialog, const QString& title) {
  auto* root = new QVBoxLayout(&dialog);
  auto* content = install_dark_dialog_chrome(dialog, root, title);
  content->setSpacing(10);
  dialog.resize(320, 150);
  return content;
}

// OK and Cancel at the bottom. `leading` (the File size label, AVIF's info mark; GitHub issues
// 855, 856) goes at the left of their row, in a `saveOptionsButtonRow` widget with them.
QDialogButtonBox* add_dialog_buttons(QVBoxLayout* content, QDialog& dialog, std::vector<QWidget*> leading = {}) {
  auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
  QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
  QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
  std::erase(leading, nullptr);
  if (leading.empty()) {
    content->addWidget(buttons);
    return buttons;
  }
  auto* row = new QWidget(&dialog);
  row->setObjectName(QStringLiteral("saveOptionsButtonRow"));
  auto* layout = new QHBoxLayout(row);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(10);
  for (auto* widget : leading) {
    widget->setParent(row);
    layout->addWidget(widget, 0, Qt::AlignVCenter);
  }
  layout->addStretch(1);
  layout->addWidget(buttons);
  content->addWidget(row);
  return buttons;
}

constexpr int kExportResizeMaxPixels = 30000;
constexpr char kExportBackgroundColorProperty[] = "patchy.exportBackgroundColor";

// The DDS form's names for the formats it can write; the Automatic items quote them.
QString dds_compression_short_name(dds::Compression compression) {
  switch (compression) {
    case dds::Compression::Uncompressed:
      return QObject::tr("Uncompressed");
    case dds::Compression::Bc1:
      return QStringLiteral("BC1 / DXT1");
    case dds::Compression::Bc3:
      return QStringLiteral("BC3 / DXT5");
    case dds::Compression::Bc4:
      return QStringLiteral("BC4 / ATI1");
    case dds::Compression::Bc5:
      return QStringLiteral("BC5 / ATI2");
    case dds::Compression::Bc7:
      return QStringLiteral("BC7");
    case dds::Compression::Automatic:
      break;
  }
  return QObject::tr("Automatic");
}

// A level of the DDS preview on the transparency checkerboard (deliberately not a theme
// role, like the canvas checkerboard) at an integer zoom with no smoothing, so block
// artifacts and BC1 cut-outs stay visible.
QPixmap dds_preview_pixmap(const PixelBuffer& rgba8, int zoom) {
  QImage image(rgba8.width(), rgba8.height(), QImage::Format_RGBA8888);
  for (std::int32_t y = 0; y < rgba8.height(); ++y) {
    const auto row = rgba8.row(y);
    std::memcpy(image.scanLine(y), row.data(), row.size());
  }
  if (zoom > 1) {
    image = image.scaled(image.width() * zoom, image.height() * zoom, Qt::IgnoreAspectRatio, Qt::FastTransformation);
  }
  QPixmap checker(16, 16);
  checker.fill(QColor(0xcc, 0xcc, 0xcc));
  {
    QPainter painter(&checker);
    painter.fillRect(0, 0, 8, 8, QColor(0x99, 0x99, 0x99));
    painter.fillRect(8, 8, 8, 8, QColor(0x99, 0x99, 0x99));
  }
  QPixmap composed(image.size());
  QPainter painter(&composed);
  painter.fillRect(composed.rect(), QBrush(checker));
  painter.drawImage(0, 0, image);
  painter.end();
  return composed;
}

// The DDS form's Preview Mipmaps window: every level of the chain the save would store,
// encoded at the form's current compression and decoded the way a reader will see it.
// The whole chain is shown even when the save writes only level 0, so the window also
// answers "what would Generate mipmaps add"; the summary says which it is.
void show_dds_mipmap_preview(QDialog& owner, const Document& document, dds::Compression compression,
                             bool mipmaps_written) {
  dds::Preview preview;
  try {
    QGuiApplication::setOverrideCursor(Qt::WaitCursor);
    const auto cursor_guard = qScopeGuard([] { QGuiApplication::restoreOverrideCursor(); });
    preview = dds::preview_levels(document, compression, /*mipmaps*/ true);
  } catch (const std::exception& error) {
    show_critical_message(&owner, QObject::tr("Mipmap preview failed"),
                          QCoreApplication::translate("QObject", error.what()),
                          QStringLiteral("ddsMipmapPreviewFailedMessageBox"));
    return;
  }
  if (preview.levels.empty()) {
    return;
  }

  QDialog dialog(&owner);
  dialog.setObjectName(QStringLiteral("ddsMipmapPreviewDialog"));
  auto* content = create_options_dialog_chrome(dialog, QObject::tr("Mipmap Preview"));
  dialog.resize(760, 640);
  dialog.setSizeGripEnabled(true);

  std::uint64_t total_bytes = 0;
  for (const auto& level : preview.levels) {
    total_bytes += level.byte_size;
  }
  const auto level_count = static_cast<int>(preview.levels.size());
  const auto& top = preview.levels.front().rgba8;
  const auto& bottom = preview.levels.back().rgba8;
  const QLocale locale;
  auto* summary = new QLabel(&dialog);
  summary->setObjectName(QStringLiteral("ddsMipmapPreviewSummary"));
  summary->setWordWrap(true);
  const auto total_text = locale.formattedDataSize(static_cast<qint64>(total_bytes));
  QString summary_text =
      level_count == 1
          ? QObject::tr("%1: one level, %2 x %3, %4 of texture data.")
                .arg(dds_compression_short_name(preview.compression))
                .arg(top.width())
                .arg(top.height())
                .arg(total_text)
          : QObject::tr("%1: %2 mip levels, %3 x %4 down to %5 x %6, %7 of texture data.")
                .arg(dds_compression_short_name(preview.compression))
                .arg(level_count)
                .arg(top.width())
                .arg(top.height())
                .arg(bottom.width())
                .arg(bottom.height())
                .arg(total_text);
  summary_text += QLatin1Char(' ');
  summary_text += mipmaps_written
                      ? QObject::tr("Every level is written: this is what the texture will sample at each size.")
                      : QObject::tr("Only level 0 is written with the current mipmap choice; the smaller levels "
                                    "show what Generate mipmaps would add.");
  summary->setText(summary_text);
  content->addWidget(summary);

  auto* zoom_row = new QHBoxLayout();
  zoom_row->setContentsMargins(0, 0, 0, 0);
  zoom_row->setSpacing(8);
  zoom_row->addWidget(new QLabel(QObject::tr("Zoom:"), &dialog));
  auto* zoom = new QComboBox(&dialog);
  zoom->setObjectName(QStringLiteral("ddsMipmapPreviewZoomCombo"));
  for (const int factor : {1, 2, 4, 8}) {
    zoom->addItem(QObject::tr("%1%").arg(factor * 100), factor);
  }
  zoom_row->addWidget(zoom);
  zoom_row->addStretch(1);
  content->addLayout(zoom_row);

  auto* scroll = new QScrollArea(&dialog);
  scroll->setObjectName(QStringLiteral("ddsMipmapPreviewScroll"));
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  // Like dialogOverflowScroll: without this the viewport paints the base color over the
  // dialog's dark chrome.
  scroll->setStyleSheet(
      QStringLiteral("QScrollArea#ddsMipmapPreviewScroll { background: transparent; }"
                     "QScrollArea#ddsMipmapPreviewScroll > QWidget > QWidget { background: transparent; }"));
  auto* levels_widget = new QWidget(scroll);
  levels_widget->setObjectName(QStringLiteral("ddsMipmapPreviewLevels"));
  auto* levels_layout = new QVBoxLayout(levels_widget);
  levels_layout->setContentsMargins(0, 0, 0, 0);
  levels_layout->setSpacing(6);
  std::vector<QLabel*> captions;
  std::vector<QLabel*> images;
  for (int index = 0; index < level_count; ++index) {
    auto* caption = new QLabel(levels_widget);
    caption->setObjectName(QStringLiteral("ddsMipmapPreviewCaption%1").arg(index));
    auto* image = new QLabel(levels_widget);
    image->setObjectName(QStringLiteral("ddsMipmapPreviewLevel%1").arg(index));
    image->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    levels_layout->addWidget(caption);
    levels_layout->addWidget(image);
    captions.push_back(caption);
    images.push_back(image);
  }
  levels_layout->addStretch(1);
  scroll->setWidget(levels_widget);
  content->addWidget(scroll, 1);

  // Zoomed pixmaps are capped at 8192 px a side (a 4096 texture at 800% would be 1 GB of
  // pixmap); a level that cannot take the chosen zoom shows at the largest one that fits
  // and its caption says so.
  const auto render_levels = [&] {
    const int wanted = zoom->currentData().toInt();
    for (int index = 0; index < level_count; ++index) {
      const auto& level = preview.levels[static_cast<std::size_t>(index)];
      int factor = wanted;
      while (factor > 1 && std::max(level.rgba8.width(), level.rgba8.height()) * factor > 8192) {
        factor /= 2;
      }
      auto caption = QObject::tr("Level %1: %2 x %3, %4")
                         .arg(index)
                         .arg(level.rgba8.width())
                         .arg(level.rgba8.height())
                         .arg(locale.formattedDataSize(static_cast<qint64>(level.byte_size)));
      if (factor != wanted) {
        caption += QLatin1Char(' ') + QObject::tr("(shown at %1%)").arg(factor * 100);
      }
      captions[static_cast<std::size_t>(index)]->setText(caption);
      images[static_cast<std::size_t>(index)]->setPixmap(dds_preview_pixmap(level.rgba8, factor));
    }
  };
  QObject::connect(zoom, &QComboBox::currentIndexChanged, &dialog, [&](int) { render_levels(); });
  render_levels();

  auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
  QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::accept);
  QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
  content->addWidget(buttons);
  exec_dialog(dialog);
}

// The shared Export section every export dialog appends below its format options: Size
// (smooth resize, pixel-art scale), Transparency (keep or fill, trim), and the reveal
// checkbox. Its choices persist through their own saveOptions/export* keys so Save/Save As
// option defaults can never pick up a stale transform.
struct ExportSectionWidgets {
  QWidget* transform_section{nullptr};  // Size + Transparency; disabled when transforms cannot apply
  QCheckBox* resize_check{nullptr};
  QSpinBox* resize_width{nullptr};
  QSpinBox* resize_height{nullptr};
  QDoubleSpinBox* resize_percent{nullptr};
  QComboBox* scale_combo{nullptr};
  QRadioButton* keep_transparency{nullptr};
  QRadioButton* fill_transparency{nullptr};
  QPushButton* background_swatch{nullptr};
  QCheckBox* trim_check{nullptr};
  QCheckBox* reveal_check{nullptr};
  QComboBox* metadata_combo{nullptr};  // null for formats that carry no metadata
  QComboBox* color_combo{nullptr};     // RGB or CMYK; null for formats without a CMYK form
  QString color_key;                   // its saveOptions/exportColor* key
  QCheckBox* black_ink_only_check{nullptr};  // beside color_combo
  QString black_ink_only_key;                // its saveOptions/exportBlackInkOnly* key
  bool resize_offered{false};              // false without a document size: the row is hidden
  bool transparency_choice_offered{true};  // false for JPEG: the fill is forced, never persisted
};

ThemedQss export_background_swatch_style(const QString& object_name, QColor color) {
  // The swatch shows the user's chosen color (user data, like the Canvas Size swatch); its
  // chrome stays on theme roles.
  return ThemedQss(QStringLiteral("QPushButton#%4 { background: rgb(%1, %2, %3); "
                                  "border: 1px solid @dlg_neutral_border; border-radius: 3px; padding: 0; "
                                  "min-width: 49px; max-width: 49px; min-height: 24px; max-height: 24px; } "
                                  "QPushButton#%4:hover { border-color: "
                                  "@dlg_neutral_border_bright; } "
                                  "QPushButton#%4:disabled { background: "
                                  "@field_bg_disabled; border-color: @field_border_disabled; } "
                                  // The application sheet's keyboard focus mark, restated.
                                  "QPushButton#%4[keyboardFocus=\"true\"]:focus { border-color: @dlg_focus_ring; }")
                       .arg(color.red())
                       .arg(color.green())
                       .arg(color.blue())
                       .arg(object_name));
}

QColor export_background_color(const QPushButton& swatch) {
  const auto color = swatch.property(kExportBackgroundColorProperty).value<QColor>();
  return color.isValid() ? color : QColor(Qt::white);
}

void set_export_background_color(QPushButton& swatch, QColor color) {
  swatch.setProperty(kExportBackgroundColorProperty, color);
  set_themed_style(swatch, export_background_swatch_style(swatch.objectName(), color));
}

QLabel* add_export_hint(QVBoxLayout* layout, QWidget* parent, const QString& text, const QString& object_name) {
  auto* hint = new QLabel(text, parent);
  hint->setObjectName(object_name);
  hint->setWordWrap(true);
  set_themed_style(*hint, QStringLiteral("color: @hint_text;"));
  layout->addWidget(hint);
  return hint;
}

QString reveal_check_label() {
#if defined(Q_OS_WIN)
  return QObject::tr("Show in Explorer when done");
#elif defined(Q_OS_MACOS)
  return QObject::tr("Show in Finder when done");
#else
  return QObject::tr("Show in file manager when done");
#endif
}

ExportSectionWidgets add_export_options_section(QVBoxLayout* content, QDialog& dialog, const QString& extension,
                                                QSize document_size) {
  ExportSectionWidgets widgets;
  auto settings = app_settings();

  auto* section = new QWidget(&dialog);
  section->setObjectName(QStringLiteral("exportTransformSection"));
  auto* section_layout = new QVBoxLayout(section);
  section_layout->setContentsMargins(0, 0, 0, 0);
  section_layout->setSpacing(8);
  widgets.transform_section = section;

  auto* size_group = new QGroupBox(QObject::tr("Size"), section);
  size_group->setObjectName(QStringLiteral("exportSizeGroup"));
  auto* size_layout = new QVBoxLayout(size_group);
  size_layout->setContentsMargins(10, 8, 10, 8);
  size_layout->setSpacing(4);

  // Resize: width, height, and percent mirror each other, aspect locked to the document.
  widgets.resize_offered = document_size.width() > 0 && document_size.height() > 0;
  auto* resize_row = new QWidget(size_group);
  resize_row->setObjectName(QStringLiteral("exportResizeRow"));
  auto* resize_layout = new QHBoxLayout(resize_row);
  resize_layout->setContentsMargins(0, 0, 0, 0);
  resize_layout->setSpacing(6);
  auto* resize_check = new QCheckBox(QObject::tr("Resize to:"), resize_row);
  resize_check->setObjectName(QStringLiteral("exportResizeCheck"));
  auto* width_spin = new UnitIntSpinBox(SpinUnit::Pixels, resize_row);
  width_spin->set_context_provider([document_size] {
    return UnitConversionContext{300.0, static_cast<double>(document_size.width())};
  });
  width_spin->setObjectName(QStringLiteral("exportResizeWidthSpin"));
  width_spin->setRange(1, kExportResizeMaxPixels);
  configure_dialog_spinbox(width_spin, 88);
  auto* height_spin = new UnitIntSpinBox(SpinUnit::Pixels, resize_row);
  height_spin->set_context_provider([document_size] {
    return UnitConversionContext{300.0, static_cast<double>(document_size.height())};
  });
  height_spin->setObjectName(QStringLiteral("exportResizeHeightSpin"));
  height_spin->setRange(1, kExportResizeMaxPixels);
  configure_dialog_spinbox(height_spin, 88);
  auto* percent_spin = new QDoubleSpinBox(resize_row);
  percent_spin->setObjectName(QStringLiteral("exportResizePercentSpin"));
  const double source_width = std::max(1, document_size.width());
  const double source_height = std::max(1, document_size.height());
  // The percent range keeps both pixel sides inside the spin-box range, so the three
  // fields can never disagree.
  const double max_percent = std::clamp(
      std::floor(kExportResizeMaxPixels * 100.0 / std::max(source_width, source_height)), 1.0, 1000.0);
  percent_spin->setRange(1.0, max_percent);
  percent_spin->setDecimals(2);
  percent_spin->setSuffix(percent_suffix());
  configure_dialog_spinbox(percent_spin, 96);
  resize_layout->addWidget(resize_check);
  resize_layout->addWidget(width_spin);
  resize_layout->addWidget(new QLabel(QString(QChar(0x00d7)), resize_row));
  resize_layout->addWidget(height_spin);
  resize_layout->addWidget(percent_spin);
  resize_layout->addStretch(1);
  size_layout->addWidget(resize_row);
  auto* resize_hint =
      add_export_hint(size_layout, size_group,
                      QObject::tr("Smooth resampling. Use the pixel art scale below for crisp enlargements."),
                      QStringLiteral("exportResizeHint"));

  const auto pixels_for = [](double source, double percent) {
    return static_cast<int>(
        std::clamp<long long>(std::llround(source * percent / 100.0), 1, kExportResizeMaxPixels));
  };
  const auto apply_percent = [width_spin, height_spin, source_width, source_height, pixels_for](double percent) {
    const QSignalBlocker block_width(width_spin);
    const QSignalBlocker block_height(height_spin);
    width_spin->setValue(pixels_for(source_width, percent));
    height_spin->setValue(pixels_for(source_height, percent));
  };
  QObject::connect(percent_spin, &QDoubleSpinBox::valueChanged, &dialog,
                   [apply_percent](double percent) { apply_percent(percent); });
  QObject::connect(width_spin, &QSpinBox::valueChanged, &dialog,
                   [percent_spin, height_spin, source_width, source_height, pixels_for](int width) {
                     const double percent = width * 100.0 / source_width;
                     const QSignalBlocker block_percent(percent_spin);
                     const QSignalBlocker block_height(height_spin);
                     percent_spin->setValue(percent);
                     height_spin->setValue(pixels_for(source_height, percent));
                   });
  QObject::connect(height_spin, &QSpinBox::valueChanged, &dialog,
                   [percent_spin, width_spin, source_width, source_height, pixels_for](int height) {
                     const double percent = height * 100.0 / source_height;
                     const QSignalBlocker block_percent(percent_spin);
                     const QSignalBlocker block_width(width_spin);
                     percent_spin->setValue(percent);
                     width_spin->setValue(pixels_for(source_width, percent));
                   });
  {
    const QSignalBlocker block_percent(percent_spin);
    percent_spin->setValue(std::clamp(
        settings.value(QStringLiteral("saveOptions/exportResizePercent"), 100.0).toDouble(), 1.0, max_percent));
  }
  apply_percent(percent_spin->value());
  const auto sync_resize_enabled = [resize_check, width_spin, height_spin, percent_spin] {
    const bool enabled = resize_check->isChecked();
    width_spin->setEnabled(enabled);
    height_spin->setEnabled(enabled);
    percent_spin->setEnabled(enabled);
  };
  QObject::connect(resize_check, &QCheckBox::toggled, &dialog,
                   [sync_resize_enabled](bool) { sync_resize_enabled(); });
  resize_check->setChecked(widgets.resize_offered &&
                           settings.value(QStringLiteral("saveOptions/exportResize"), false).toBool());
  sync_resize_enabled();
  if (!widgets.resize_offered) {
    resize_row->hide();
    resize_hint->hide();
  }

  // Pixel-art scale: whole-pixel replication, so the hint says who it is for.
  auto* scale_row = new QWidget(size_group);
  auto* scale_layout = new QHBoxLayout(scale_row);
  scale_layout->setContentsMargins(0, 0, 0, 0);
  scale_layout->setSpacing(10);
  scale_layout->addWidget(new QLabel(QObject::tr("Pixel art scale:"), scale_row));
  auto* scale_combo = new QComboBox(scale_row);
  scale_combo->setObjectName(QStringLiteral("exportScaleCombo"));
  scale_combo->addItem(QObject::tr("1x (off)"), 1);
  for (const auto scale : {2, 4, 8}) {
    scale_combo->addItem(QObject::tr("%1x").arg(scale), scale);
  }
  const auto stored_scale = settings.value(QStringLiteral("saveOptions/exportScale"), 1).toInt();
  scale_combo->setCurrentIndex(std::max(0, scale_combo->findData(stored_scale)));
  scale_layout->addWidget(scale_combo, 1);
  size_layout->addWidget(scale_row);
  add_export_hint(size_layout, size_group,
                  QObject::tr("Enlarges by whole pixels with no smoothing, so pixel art and sprites stay crisp. "
                              "Leave at 1x for photos and paintings."),
                  QStringLiteral("exportScaleHint"));
  section_layout->addWidget(size_group);

  auto* transparency_group = new QGroupBox(QObject::tr("Transparency"), section);
  transparency_group->setObjectName(QStringLiteral("exportTransparencyGroup"));
  auto* transparency_layout = new QVBoxLayout(transparency_group);
  transparency_layout->setContentsMargins(10, 8, 10, 8);
  transparency_layout->setSpacing(4);
  const QColor stored_background(settings.value(QStringLiteral("saveOptions/exportBackgroundColor")).toString());
  widgets.transparency_choice_offered = !is_jpeg_extension(extension);
  // JPEG has no alpha: transparent areas always take the background color.
  const auto transparency = add_transparency_choice(
      transparency_layout, transparency_group, dialog, QStringLiteral("export"),
      stored_background.isValid() ? stored_background : QColor(Qt::white),
      settings.value(QStringLiteral("saveOptions/exportFillTransparent"), false).toBool(),
      /*forced_fill*/ !widgets.transparency_choice_offered);
  auto* keep_transparency = transparency.keep;
  auto* fill_transparency = transparency.fill;
  auto* background_swatch = transparency.swatch;
  auto* trim_check = new QCheckBox(QObject::tr("Trim transparent edges"), transparency_group);
  trim_check->setObjectName(QStringLiteral("exportTrimCheck"));
  trim_check->setChecked(settings.value(QStringLiteral("saveOptions/exportTrim"), false).toBool());
  transparency_layout->addWidget(trim_check);
  section_layout->addWidget(transparency_group);
  content->addWidget(section);

  // File Info metadata (docs/file-info.md), for the formats that can carry it. Export
  // defaults to None; Save and Save As always keep everything.
  const auto lower_extension = normalized_save_extension(extension);
  if (is_jpeg_extension(lower_extension) || is_webp_extension(lower_extension) ||
      lower_extension == QStringLiteral("png") || lower_extension == QStringLiteral("tif") ||
      lower_extension == QStringLiteral("tiff") || lower_extension == QStringLiteral("gif") ||
      is_jxl_extension(lower_extension) || is_avif_extension(lower_extension)) {
    auto* metadata_row = new QWidget(&dialog);
    auto* metadata_layout = new QHBoxLayout(metadata_row);
    metadata_layout->setContentsMargins(0, 0, 0, 0);
    metadata_layout->addWidget(new QLabel(QObject::tr("Metadata:"), metadata_row));
    auto* metadata_combo = new QComboBox(metadata_row);
    metadata_combo->setObjectName(QStringLiteral("exportMetadataCombo"));
    add_export_metadata_choices(*metadata_combo);
    metadata_combo->setToolTip(
        QObject::tr("File Info metadata to include. The color profile and resolution are always kept."));
    const auto stored = settings.value(QStringLiteral("saveOptions/exportMetadata"),
                                       metadata_policy_key(metadata::MetadataPolicy::None))
                            .toString();
    metadata_combo->setCurrentIndex(std::max(0, metadata_combo->findData(stored)));
    metadata_layout->addWidget(metadata_combo);
    metadata_layout->addStretch(1);
    content->addWidget(metadata_row);
    widgets.metadata_combo = metadata_combo;
  }

  // CMYK output for print (docs/cmyk.md), remembered per format.
  const auto color_key = cmyk_color_settings_key(lower_extension);
  if (!color_key.isEmpty()) {
    auto* color_row = new QWidget(&dialog);
    auto* color_layout = new QHBoxLayout(color_row);
    color_layout->setContentsMargins(0, 0, 0, 0);
    color_layout->addWidget(new QLabel(QObject::tr("Color:"), color_row));
    auto* color_combo = new QComboBox(color_row);
    color_combo->setObjectName(QStringLiteral("exportColorCombo"));
    color_combo->addItem(QObject::tr("RGB"), QStringLiteral("rgb"));
    const auto space = working_cmyk_space();
    const auto profile = QString::fromStdString(space->profile_description());
    color_combo->addItem(space->has_profile() && !profile.isEmpty() ? QObject::tr("CMYK (%1)").arg(profile)
                                                                    : QObject::tr("CMYK"),
                         QStringLiteral("cmyk"));
    if (!space->has_profile()) {
      // The formula cannot describe the inks to a print shop.
      if (auto* model = qobject_cast<QStandardItemModel*>(color_combo->model())) {
        model->item(1)->setEnabled(false);
      }
    }
    color_combo->setToolTip(QObject::tr(
        "CMYK separates the image through the CMYK profile chosen in Preferences and embeds that profile. "
        "Transparent areas print as paper white. Patchy opens CMYK files as RGB again."));
    const bool stored_cmyk = settings.value(color_key).toString() == QStringLiteral("cmyk") && space->has_profile();
    color_combo->setCurrentIndex(stored_cmyk ? 1 : 0);
    color_layout->addWidget(color_combo);
    auto* black_ink_only = new QCheckBox(QObject::tr("Black and grays in black ink only"), color_row);
    black_ink_only->setObjectName(QStringLiteral("exportBlackInkOnlyCheck"));
    black_ink_only->setToolTip(QObject::tr(
        "Prints black text and gray areas with black ink alone instead of a mix of all four inks, so "
        "small type stays sharp even when the press is slightly out of register. Colored areas are "
        "separated through the profile as usual."));
    const auto black_ink_only_key = cmyk_black_ink_only_settings_key(lower_extension);
    black_ink_only->setChecked(settings.value(black_ink_only_key, false).toBool());
    const auto sync_black_ink_only = [color_combo, black_ink_only] {
      black_ink_only->setEnabled(color_combo->isEnabled() &&
                                 color_combo->currentData().toString() == QStringLiteral("cmyk"));
    };
    QObject::connect(color_combo, &QComboBox::currentIndexChanged, &dialog, [sync_black_ink_only] { sync_black_ink_only(); });
    sync_black_ink_only();
    color_layout->addWidget(black_ink_only);
    color_layout->addStretch(1);
    content->addWidget(color_row);
    widgets.color_combo = color_combo;
    widgets.color_key = color_key;
    widgets.black_ink_only_check = black_ink_only;
    widgets.black_ink_only_key = black_ink_only_key;
  }

  auto* reveal_check = new QCheckBox(reveal_check_label(), &dialog);
  reveal_check->setObjectName(QStringLiteral("exportRevealCheck"));
  reveal_check->setChecked(
      settings.value(QStringLiteral("saveOptions/exportRevealInFileExplorer"), false).toBool());
#ifdef Q_OS_WASM
  reveal_check->hide();  // no file manager to open from a browser tab
#endif
  content->addWidget(reveal_check);

  widgets.resize_check = resize_check;
  widgets.resize_width = width_spin;
  widgets.resize_height = height_spin;
  widgets.resize_percent = percent_spin;
  widgets.scale_combo = scale_combo;
  widgets.keep_transparency = keep_transparency;
  widgets.fill_transparency = fill_transparency;
  widgets.background_swatch = background_swatch;
  widgets.trim_check = trim_check;
  widgets.reveal_check = reveal_check;
  return widgets;
}

// Reads the section into the options and persists its keys. Runs after the dialog was
// accepted (it is hidden by then, so only enabled state is consulted, never visibility).
// `persist` false only reads the choices (the File size estimate, GitHub issue 855).
void apply_export_section(ImageSaveOptions& options, const ExportSectionWidgets& widgets, bool persist = true) {
  auto app = app_settings();
  // Without `persist` the choices are only read: nothing reaches the settings.
  struct Store {
    QSettings* target;
    bool on;
    void setValue(const QString& key, const QVariant& value) const {
      if (on) {
        target->setValue(key, value);
      }
    }
  } settings{&app, persist};
  if (widgets.transform_section->isEnabled()) {
    options.export_scale = widgets.scale_combo->currentData().toInt();
    settings.setValue(QStringLiteral("saveOptions/exportScale"), options.export_scale);
    if (widgets.resize_offered) {
      const bool resize = widgets.resize_check->isChecked();
      settings.setValue(QStringLiteral("saveOptions/exportResize"), resize);
      settings.setValue(QStringLiteral("saveOptions/exportResizePercent"), widgets.resize_percent->value());
      if (resize) {
        options.export_width = widgets.resize_width->value();
        options.export_height = widgets.resize_height->value();
      }
    }
    options.export_fill_transparent = widgets.fill_transparency->isChecked();
    options.export_background_color = export_background_color(*widgets.background_swatch);
    if (widgets.transparency_choice_offered) {
      settings.setValue(QStringLiteral("saveOptions/exportFillTransparent"), options.export_fill_transparent);
    }
    settings.setValue(QStringLiteral("saveOptions/exportBackgroundColor"), options.export_background_color.name());
    options.export_trim_transparent = widgets.trim_check->isChecked();
    settings.setValue(QStringLiteral("saveOptions/exportTrim"), options.export_trim_transparent);
  }
  if (widgets.color_combo != nullptr) {
    options.export_color_explicit = true;
    options.export_cmyk = widgets.color_combo->isEnabled() &&
                          widgets.color_combo->currentData().toString() == QStringLiteral("cmyk");
    if (widgets.color_combo->isEnabled()) {
      settings.setValue(widgets.color_key, widgets.color_combo->currentData().toString());
    }
    options.export_black_ink_only = options.export_cmyk && widgets.black_ink_only_check->isChecked();
    if (options.export_cmyk) {
      settings.setValue(widgets.black_ink_only_key, widgets.black_ink_only_check->isChecked());
    }
  }
  if (widgets.metadata_combo != nullptr) {
    const auto key = widgets.metadata_combo->currentData().toString();
    options.metadata_policy = metadata_policy_from_key(key).value_or(metadata::MetadataPolicy::None);
    settings.setValue(QStringLiteral("saveOptions/exportMetadata"), key);
  }
#ifndef Q_OS_WASM
  options.export_reveal_in_file_explorer = widgets.reveal_check->isChecked();
  settings.setValue(QStringLiteral("saveOptions/exportRevealInFileExplorer"),
                    options.export_reveal_in_file_explorer);
#endif
}

// Every prompt starts from no transform: only the export section can turn one on, so a
// Save/Save As can never inherit a stale export choice.
void reset_export_options(ImageSaveOptions& options) {
  options.export_scale = 1;
  options.export_trim_transparent = false;
  options.export_width = 0;
  options.export_height = 0;
  options.export_fill_transparent = false;
  options.export_reveal_in_file_explorer = false;
  options.export_cmyk = false;
  options.export_black_ink_only = false;
  options.export_color_explicit = false;
  options.metadata_policy = metadata::MetadataPolicy::All;
}

// How tall a frameless options dialog may be: the available height of its owner's screen.
int available_dialog_height(const QDialog& dialog) {
  QScreen* screen = nullptr;
  if (auto* parent = dialog.parentWidget(); parent != nullptr) {
    screen = parent->window()->screen();
  }
  if (screen == nullptr) {
    screen = QGuiApplication::primaryScreen();
  }
  return screen != nullptr ? screen->availableGeometry().height() : QWIDGETSIZE_MAX;
}

constexpr char kBodyScrollName[] = "saveOptionsBodyScroll";

// The height a layout needs at `width` with every row at its size hint. QFormLayout answers
// heightForWidth at any width but its size-hint width from its rows' minimum heights, which
// squeezed fields and buttons; its size hint has them at full height, and the height for the
// width adds the lines wrapped labels need.
int layout_needed_height(QLayout& layout, int width) {
  const int hint = layout.totalSizeHint().height();
  return layout.hasHeightForWidth() ? std::max(hint, layout.totalHeightForWidth(width)) : hint;
}

// Polishes every child (the dialog's style sheet grows the fields with - and + buttons) and
// drops the cached hints, so a measurement sees the sizes the shown dialog will have. A layout
// keeps each widget's hint from before the style applied until that widget calls
// updateGeometry (a spin box does not when its sheet makes it taller), so every child does.
void polish_for_measuring(QWidget& root) {
  root.ensurePolished();
  for (auto* child : root.findChildren<QWidget*>()) {
    child->ensurePolished();
    child->updateGeometry();
  }
  for (auto* layout : root.findChildren<QLayout*>()) {
    layout->invalidate();
  }
  if (root.layout() != nullptr) {
    root.layout()->invalidate();
  }
}

// The scrolling body is never shorter than its rows need at its width: it scrolls instead.
// `remeasure` polishes and drops every cached hint first; a layout request (Qt already dropped
// what changed) measures as it stands, so the requests it causes end.
void hold_scroll_body_height(QScrollArea& scroll, bool remeasure = true) {
  auto* body = scroll.widget();
  if (body == nullptr || body->layout() == nullptr) {
    return;
  }
  if (remeasure) {
    polish_for_measuring(*body);
  }
  const int needed = layout_needed_height(*body->layout(), scroll.viewport()->width());
  if (body->minimumHeight() != needed) {
    body->setMinimumHeight(needed);
  }
}

// The height the dialog's content needs at its current width, up to the screen. A dialog with a
// scrolling body (install_scrolling_body) measures the body inside it.
void fit_options_dialog_height(QDialog& dialog) {
  auto* root = dialog.layout();
  if (root == nullptr) {
    return;
  }
  auto* scroll = dialog.findChild<QScrollArea*>(QLatin1String(kBodyScrollName), Qt::FindDirectChildrenOnly);
  if (scroll != nullptr && scroll->widget() != nullptr && scroll->widget()->layout() != nullptr) {
    hold_scroll_body_height(*scroll);
    const int needed = dialog.height() - scroll->height() + scroll->widget()->minimumHeight();
    dialog.resize(dialog.width(), std::min(needed, available_dialog_height(dialog)));
    return;
  }
  polish_for_measuring(dialog);
  root->activate();
  const int needed = layout_needed_height(*root, dialog.width());
  dialog.resize(dialog.width(), std::min(std::max(needed, dialog.minimumHeight()), available_dialog_height(dialog)));
}

// Keeps hold_scroll_body_height current as the viewport's width changes and when the body's
// rows change (a group shown or hidden, a style applied once the dialog shows).
class ScrollBodyHeightKeeper final : public QObject {
public:
  explicit ScrollBodyHeightKeeper(QScrollArea& scroll) : QObject(&scroll), scroll_(scroll) {}

protected:
  bool eventFilter(QObject* watched, QEvent* event) override {
    if (event->type() == QEvent::Resize && watched == scroll_.viewport()) {
      const auto* resize = static_cast<QResizeEvent*>(event);
      if (resize->size().width() != resize->oldSize().width()) {
        hold_scroll_body_height(scroll_);
      }
    } else if (event->type() == QEvent::LayoutRequest && watched == scroll_.widget()) {
      hold_scroll_body_height(scroll_, /*remeasure*/ false);
    }
    return QObject::eventFilter(watched, event);
  }

private:
  QScrollArea& scroll_;
};

// Export As dialogs with the Size, Transparency and Metadata sections can be taller than the
// screen (GitHub issue 854: a 1080p screen squeezed the Size notes over their fields). The body
// goes into a scroll area that scrolls only when the dialog is shorter than its content, with
// OK and Cancel below it, always in sight. The dialog keeps the size its layout asked for, up
// to the screen's available height.
void install_scrolling_body(QDialog& dialog, QVBoxLayout* content, QDialogButtonBox* buttons) {
  auto* root = qobject_cast<QVBoxLayout*>(dialog.layout());
  auto* body = content->parentWidget();
  if (root == nullptr || body == nullptr || root->indexOf(body) < 0) {
    return;
  }
  const QSize natural = dialog.size();
  // The buttons, or the row that holds them with what sits at their left.
  QWidget* bottom = buttons->parentWidget() == body ? static_cast<QWidget*>(buttons) : buttons->parentWidget();
  content->removeWidget(bottom);
  const auto margins = content->contentsMargins();
  // The gap the buttons had above them, now the body's bottom edge.
  content->setContentsMargins(margins.left(), margins.top(), margins.right(), content->spacing());

  auto* scroll = new QScrollArea(&dialog);
  scroll->setObjectName(QLatin1String(kBodyScrollName));
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  scroll->setStyleSheet(QStringLiteral("QScrollArea#saveOptionsBodyScroll { background: transparent; }"
                                       "QScrollArea#saveOptionsBodyScroll > QWidget > QWidget { background: transparent; }"));
  if (auto* item = root->replaceWidget(body, scroll); item != nullptr) {
    delete item;
  }
  scroll->setWidget(body);

  auto* bar = new QWidget(&dialog);
  bar->setObjectName(QStringLiteral("saveOptionsButtonBar"));
  auto* bar_layout = new QVBoxLayout(bar);
  bar_layout->setContentsMargins(margins.left(), 0, margins.right(), margins.bottom());
  bottom->setParent(bar);
  bar_layout->addWidget(bottom);
  root->addWidget(bar);

  const int available = available_dialog_height(dialog);
  const bool scrolls = natural.height() > available;
  // Room for the scroll bar when it shows, so the body keeps its width.
  const int bar_width = scrolls ? std::max(scroll->verticalScrollBar()->sizeHint().width(),
                                           scroll->style()->pixelMetric(QStyle::PM_ScrollBarExtent))
                                : 0;
  scroll->setMinimumWidth(body->minimumSizeHint().width() + bar_width);
  dialog.resize(natural.width() + bar_width, std::min(natural.height(), available));
  // Follow the viewport's width (a resized dialog, the scroll bar coming and going).
  auto* keeper = new ScrollBodyHeightKeeper(*scroll);
  scroll->viewport()->installEventFilter(keeper);
  body->installEventFilter(keeper);
  hold_scroll_body_height(*scroll);
}

// Export forms outgrow the branch resize() sizes; the layout decides from a sensible width.
// Not adjustSize(): it caps a dialog at two thirds of the screen, and a tall form (BMP,
// Proton texture) then squeezes its wrapped hints (the clipped_labels tests guard this).
// The height comes from the layout's height-for-width so the wrapped labels get the lines
// they need at the chosen width.
void finish_export_dialog_size(QDialog& dialog) {
  // Measured with the style the shown dialog will have: unpolished fields are shorter, and a
  // dialog sized from them squeezed its rows (GitHub issue 854).
  polish_for_measuring(dialog);
  dialog.setMinimumWidth(460);
  auto* layout = dialog.layout();
  if (layout == nullptr) {
    dialog.adjustSize();
    return;
  }
  const auto hint = layout->totalSizeHint();
  const int width = std::max(dialog.minimumWidth(), hint.width());
  const int height =
      layout->hasHeightForWidth() ? std::max(hint.height(), layout->totalHeightForWidth(width)) : hint.height();
  dialog.resize(width, height);
}

// Appends the shared Export section (export forms only) and the OK/Cancel buttons, then
// lets an export form grow to fit its extra rows, scrolling when that is past the screen
// (install_scrolling_body). Returns the section for apply_export_section.
std::optional<ExportSectionWidgets> finish_options_dialog(QVBoxLayout* content, QDialog& dialog, bool for_export,
                                                          const QString& extension, QSize document_size,
                                                          QDialogButtonBox** buttons_out = nullptr,
                                                          std::vector<QWidget*> button_row_leading = {}) {
  std::optional<ExportSectionWidgets> section;
  if (for_export) {
    section = add_export_options_section(content, dialog, extension, document_size);
  }
  auto* buttons = add_dialog_buttons(content, dialog, std::move(button_row_leading));
  if (buttons_out != nullptr) {
    *buttons_out = buttons;
  }
  if (for_export) {
    finish_export_dialog_size(dialog);
    install_scrolling_body(dialog, content, buttons);
  } else if (auto* layout = dialog.layout(); layout != nullptr && layout->hasHeightForWidth()) {
    // The branch resize() heights predate longer wrapped notes (the animation explanation's
    // "all" sentence, a translation): grow to what the wrapped labels need at this width.
    dialog.resize(dialog.width(), std::max(dialog.height(), layout->totalHeightForWidth(dialog.width())));
  }
  return section;
}

constexpr int kFileSizeDebounceMs = 200;
constexpr char kFileSizeLabelName[] = "saveOptionsFileSizeLabel";

// "File size:" at the left of OK and Cancel in the JPEG, WebP, GIF, PNG, JPEG 2000, AVIF and
// JPEG XL options dialogs (GitHub issues 855 and 856). Export for Web's preview engine encodes
// the document in the background with the dialog's choices (web_export_size_job: the writers a
// save uses, so the number is the file the save writes, the animation and the Export section
// included), one encode at a time and the newest choices first. A change shows the last size
// marked " ..." until the new one lands, or at once when those choices were encoded before.
// Nothing waits for an encode: one that closing the dialog leaves running finishes on its
// worker, and its result is dropped.
class FileSizeEstimate final : public QObject {
public:
  FileSizeEstimate(QDialog& dialog, QLabel& label, const Document& document, const QString& extension,
                   std::function<ImageSaveOptions()> read, std::function<void(const WebExportResult&)> on_result)
      : QObject(&dialog),
        label_(label),
        extension_(extension),
        read_(std::move(read)),
        on_result_(std::move(on_result)),
        engine_(std::make_shared<const Document>(document)) {
    debounce_.setSingleShot(true);
    debounce_.setInterval(kFileSizeDebounceMs);
    QObject::connect(&debounce_, &QTimer::timeout, this, [this] { engine_.request({current_job_}); });
    engine_.set_result_callback([this](const WebExportJob& job, const WebExportResult& result) {
      if (job.signature != current_job_.signature) {
        return;
      }
      if (!result.error.isEmpty() || result.bytes == nullptr) {
        show(QObject::tr("failed"));
        return;
      }
      last_ = web_export_data_size_text(result.bytes->size());
      show(last_);
      if (on_result_) {
        on_result_(result);
      }
    });
    QObject::connect(&dialog, &QDialog::finished, this, [this](int) {
      // The dialog's choices are read until it closes, never while it is torn down.
      closed_ = true;
      debounce_.stop();
      engine_.close();
    });
    current_job_ = web_export_size_job(extension_, read_());
    show(QObject::tr("encoding..."));
    engine_.request({current_job_});
  }

  // Follows every field, check, radio and combo of the dialog, and the background swatch.
  void watch(QDialog& dialog) {
    for (auto* button : dialog.findChildren<QAbstractButton*>()) {
      if (button->isCheckable()) {
        QObject::connect(button, &QAbstractButton::toggled, this, [this](bool) { changed(); });
      } else if (button->property(kExportBackgroundColorProperty).isValid()) {
        button->installEventFilter(this);
      }
    }
    for (auto* spin : dialog.findChildren<QSpinBox*>()) {
      QObject::connect(spin, &QSpinBox::valueChanged, this, [this](int) { changed(); });
    }
    for (auto* spin : dialog.findChildren<QDoubleSpinBox*>()) {
      QObject::connect(spin, &QDoubleSpinBox::valueChanged, this, [this](double) { changed(); });
    }
    for (auto* combo : dialog.findChildren<QComboBox*>()) {
      QObject::connect(combo, &QComboBox::currentIndexChanged, this, [this](int) { changed(); });
    }
  }

protected:
  bool eventFilter(QObject* watched, QEvent* event) override {
    if (event->type() == QEvent::DynamicPropertyChange) {
      changed();
    }
    return QObject::eventFilter(watched, event);
  }

private:
  void changed() {
    if (closed_) {
      return;
    }
    auto job = web_export_size_job(extension_, read_());
    if (job.signature == current_job_.signature) {
      return;
    }
    current_job_ = std::move(job);
    if (const auto cached = engine_.cached(current_job_.signature); cached.has_value() && cached->bytes != nullptr) {
      debounce_.stop();
      last_ = web_export_data_size_text(cached->bytes->size());
      show(last_);
      if (on_result_) {
        on_result_(*cached);
      }
      return;
    }
    show(last_.isEmpty() ? QObject::tr("encoding...") : last_ + QStringLiteral(" ..."));
    debounce_.start();
  }

  void show(const QString& size) { label_.setText(QObject::tr("File size: %1").arg(size)); }

  QLabel& label_;
  QString extension_;
  std::function<ImageSaveOptions()> read_;
  std::function<void(const WebExportResult&)> on_result_;
  WebExportPreviewEngine engine_;
  QTimer debounce_;
  WebExportJob current_job_;
  QString last_;
  bool closed_{false};
};

// The label FileSizeEstimate fills, made before the button row that holds it; null without a
// document to encode.
QLabel* make_file_size_label(QDialog& dialog, const Document* document) {
  if (document == nullptr || document->width() <= 0 || document->height() <= 0) {
    return nullptr;
  }
  auto* label = new QLabel(&dialog);
  label->setObjectName(QLatin1String(kFileSizeLabelName));
  label->setToolTip(QObject::tr("Estimated size of the saved file at these settings."));
  return label;
}

// Starts the estimate once the dialog has every control (the Export section included).
// `on_result` sees each encode of the current choices as it lands (GIF Options' swatches).
void start_file_size_estimate(QDialog& dialog, QLabel* label, const Document* document, const QString& extension,
                              std::function<ImageSaveOptions()> read,
                              std::function<void(const WebExportResult&)> on_result = {}) {
  if (label == nullptr || document == nullptr) {
    return;
  }
  auto* estimate = new FileSizeEstimate(dialog, *label, *document, extension, std::move(read), std::move(on_result));
  estimate->watch(dialog);
}

}  // namespace

void add_export_metadata_choices(QComboBox& combo) {
  const auto add = [&combo](const QString& label, metadata::MetadataPolicy policy, const QString& tip) {
    combo.addItem(label, metadata_policy_key(policy));
    combo.setItemData(combo.count() - 1, tip, Qt::ToolTipRole);
  };
  add(QObject::tr("None"), metadata::MetadataPolicy::None,
      QObject::tr("No File Info metadata. The color profile and resolution are kept."));
  add(QObject::tr("Basic"), metadata::MetadataPolicy::Basic,
      QObject::tr("Patchy as the creating application, the export dates and a history entry, as Basic in "
                  "Preferences writes them. Nothing from the document's File Info."));
  add(QObject::tr("Copyright and Contact Info"), metadata::MetadataPolicy::CopyrightAndContact,
      QObject::tr("The author, copyright notice and contact details from File Info."));
  add(QObject::tr("All"), metadata::MetadataPolicy::All, QObject::tr("Everything in File Info."));
}

QString export_reveal_check_label() { return reveal_check_label(); }

QString animation_keep_earlier_frames_label() { return QObject::tr("Keep earlier frames"); }

const std::array<int, 5>& animation_frame_delay_presets_ms() {
  static constexpr std::array<int, 5> presets{50, 100, 200, 500, 1000};
  return presets;
}

// One rule per line, so the info mark's tip (readable_tooltip_html) and Export for Web's label
// show them as separate paragraphs (GitHub issue 863 follow-up).
QString animation_explanation_text(AnimationTimingKind kind) {
  QStringList rules{QObject::tr("Each visible top-level layer becomes one frame, with the top layer first.")};
  if (kind == AnimationTimingKind::Gif) {
    rules.push_back(QObject::tr("Hidden layers are skipped."));
  }
  rules.push_back(QObject::tr("A layer named \"all\" is drawn in every frame instead of being one, and each layer "
                              "inside a group named \"all\" is its own frame."));
  if (kind == AnimationTimingKind::Gif) {
    rules.push_back(QObject::tr("A layer name ending in a time, like \"blink 0.25s\", overrides the default delay "
                                "for that frame."));
    rules.push_back(QObject::tr("The animation loops forever."));
  } else {
    rules.push_back(QObject::tr("A name ending in a time, like \"blink 0.033s\", sets that frame's delay."));
    rules.push_back(QObject::tr("Play count includes the first play."));
  }
  return rules.join(QLatin1Char('\n'));
}

namespace {

// A preset's text in the field's own form, without trailing zeros ("0.05 s", "1 s").
QString frame_delay_preset_text(const QDoubleSpinBox& field, int delay_ms) {
  auto locale = field.locale();
  locale.setNumberOptions(locale.numberOptions() | QLocale::OmitGroupSeparator);
  auto text = locale.toString(delay_ms / 1000.0, 'f', field.decimals());
  const auto point = locale.decimalPoint();
  if (text.contains(point)) {
    while (text.endsWith(QLatin1Char('0'))) text.chop(1);
    if (text.endsWith(point)) text.chop(point.size());
  }
  return text + field.suffix();
}

}  // namespace

AnimationTimingControls create_animation_timing_controls(QWidget* parent, AnimationTimingKind kind,
                                                         const QString& object_prefix, int delay_ms,
                                                         int loop_count, bool keep_earlier_frames,
                                                         bool explanation_label) {
  AnimationTimingControls controls;
  controls.kind = kind;
  controls.controls = new QWidget(parent);
  controls.form = new QFormLayout(controls.controls);
  controls.form->setContentsMargins(0, 0, 0, 0);
  // The field and its presets drop-down, as the Animation Preview's delay field has them
  // (GitHub issue 854).
  auto* delay_row = new QWidget(controls.controls);
  auto* delay_layout = new QHBoxLayout(delay_row);
  delay_layout->setContentsMargins(0, 0, 0, 0);
  delay_layout->setSpacing(1);
  controls.frame_delay = new QDoubleSpinBox(delay_row);
  controls.frame_delay->setObjectName(object_prefix + QStringLiteral("FrameDelaySpin"));
  controls.frame_delay->setSuffix(QObject::tr(" s"));
  if (kind == AnimationTimingKind::Gif) {
    controls.frame_delay->setRange(0.0, 655.35);  // the u16 centisecond wire range
    controls.frame_delay->setDecimals(2);
    controls.frame_delay->setSingleStep(0.05);
    configure_dialog_spinbox(controls.frame_delay, 96);
  } else {
    controls.frame_delay->setDecimals(3);
    controls.frame_delay->setRange(0, animation::kMaxFrameDelayMs / 1000.0);
    configure_dialog_spinbox(controls.frame_delay, 110);
  }
  set_animation_timing_delay_ms(controls, delay_ms);
  std::vector<DoubleSpinPreset> presets;
  for (const int preset_ms : animation_frame_delay_presets_ms()) {
    presets.push_back({frame_delay_preset_text(*controls.frame_delay, preset_ms), preset_ms / 1000.0});
  }
  controls.delay_presets = make_spin_presets_button(
      controls.frame_delay, delay_row, object_prefix + QStringLiteral("FrameDelayPresetsButton"),
      object_prefix + QStringLiteral("FrameDelayPresetsMenu"), QObject::tr("Frame delay presets"), presets);
  append_themed_style(*controls.delay_presets, spin_presets_button_style());
  delay_layout->addWidget(controls.frame_delay);
  delay_layout->addWidget(controls.delay_presets);
  delay_layout->addStretch(1);
  controls.form->addRow(QObject::tr("Default frame delay:"), delay_row);
  if (kind != AnimationTimingKind::Gif) {
    // Forever on the Play count row, after the count it turns off (GitHub issue 854).
    auto* plays_row = new QWidget(controls.controls);
    auto* plays_layout = new QHBoxLayout(plays_row);
    plays_layout->setContentsMargins(0, 0, 0, 0);
    plays_layout->setSpacing(12);
    controls.plays = new QSpinBox(plays_row);
    controls.plays->setObjectName(object_prefix + QStringLiteral("PlayCountSpin"));
    controls.plays->setRange(1, 65535);
    configure_dialog_spinbox(controls.plays, 96);
    controls.forever_check = new QCheckBox(QObject::tr("Forever"), plays_row);
    controls.forever_check->setObjectName(object_prefix + QStringLiteral("ForeverCheck"));
    plays_layout->addWidget(controls.plays);
    plays_layout->addWidget(controls.forever_check);
    plays_layout->addStretch(1);
    controls.form->addRow(QObject::tr("Play count:"), plays_row);
    auto* plays = controls.plays;
    QObject::connect(controls.forever_check, &QCheckBox::toggled, plays, [plays](bool checked) { plays->setEnabled(!checked); });
    set_animation_timing_loop_count(controls, loop_count);
  }
  if (explanation_label) {
    controls.explanation = new QLabel(animation_explanation_text(kind), parent);
    controls.explanation->setObjectName(object_prefix + QStringLiteral("AnimationExplanationLabel"));
    controls.explanation->setWordWrap(true);
  }
  // GitHub issue 780: frames that stay on screen (animation::animation_frame_stack over the
  // frames so far). The last row, in the field column under the timing fields (GitHub issue 854).
  controls.keep_earlier_check = new QCheckBox(animation_keep_earlier_frames_label(), controls.controls);
  controls.keep_earlier_check->setObjectName(object_prefix + QStringLiteral("KeepEarlierFramesCheck"));
  controls.keep_earlier_check->setToolTip(
      QObject::tr("Each frame is drawn together with the frames before it, so the last frame shows them all. "
                  "The layers keep their order in the stack."));
  controls.keep_earlier_check->setChecked(keep_earlier_frames);
  controls.form->addRow(QString(), controls.keep_earlier_check);
  return controls;
}

int animation_timing_delay_ms(const AnimationTimingControls& controls) {
  if (controls.kind == AnimationTimingKind::Gif) {
    return static_cast<int>(std::clamp<long long>(std::llround(controls.frame_delay->value() * 100.0), 0, 0xffff)) * 10;
  }
  return static_cast<int>(std::llround(controls.frame_delay->value() * 1000));
}

void set_animation_timing_delay_ms(const AnimationTimingControls& controls, int delay_ms) {
  if (controls.kind == AnimationTimingKind::Gif) {
    controls.frame_delay->setValue(std::clamp((delay_ms + 5) / 10, 0, 0xffff) / 100.0);
  } else {
    controls.frame_delay->setValue(delay_ms / 1000.0);
  }
}

int animation_timing_loop_count(const AnimationTimingControls& controls) {
  if (controls.forever_check == nullptr || controls.forever_check->isChecked()) {
    return 0;
  }
  return controls.plays->value();
}

void set_animation_timing_loop_count(const AnimationTimingControls& controls, int loop_count) {
  if (controls.forever_check == nullptr) {
    return;
  }
  controls.forever_check->setChecked(loop_count == 0);
  controls.plays->setValue(std::max(1, loop_count));
  controls.plays->setEnabled(!controls.forever_check->isChecked());
}

TransparencyChoiceWidgets add_transparency_choice(QVBoxLayout* layout, QWidget* parent, QWidget& picker_parent,
                                                  const QString& object_prefix, QColor color, bool fill,
                                                  bool forced_fill, std::function<void()> changed, bool one_row) {
  TransparencyChoiceWidgets widgets;
  widgets.keep = new QRadioButton(QObject::tr("Keep transparent"), parent);
  widgets.keep->setObjectName(object_prefix + QStringLiteral("KeepTransparencyRadio"));
  widgets.fill_row = new QWidget(parent);
  auto* fill_layout = new QHBoxLayout(widgets.fill_row);
  fill_layout->setContentsMargins(0, 0, 0, 0);
  fill_layout->setSpacing(8);
  widgets.fill = new QRadioButton(QObject::tr("Fill with:"), widgets.fill_row);
  widgets.fill->setObjectName(object_prefix + QStringLiteral("FillTransparencyRadio"));
  widgets.background_label = new QLabel(QObject::tr("Background:"), widgets.fill_row);
  widgets.background_label->setObjectName(object_prefix + QStringLiteral("BackgroundLabel"));
  widgets.swatch = new QPushButton(widgets.fill_row);
  widgets.swatch->setObjectName(object_prefix + QStringLiteral("BackgroundColorSwatch"));
  widgets.swatch->setAccessibleName(QObject::tr("Background color"));
  widgets.swatch->setToolTip(QObject::tr("Choose background color"));
  widgets.swatch->setCursor(Qt::PointingHandCursor);
  widgets.swatch->setFocusPolicy(Qt::StrongFocus);
  widgets.swatch->setFixedSize(49, 24);
  fill_layout->addWidget(widgets.fill);
  fill_layout->addWidget(widgets.background_label);
  fill_layout->addWidget(widgets.swatch);
  fill_layout->addStretch(1);
  auto* buttons = new QButtonGroup(parent);
  buttons->addButton(widgets.keep);
  buttons->addButton(widgets.fill);
  set_export_background_color(*widgets.swatch, color.isValid() ? color : QColor(Qt::white));
  widgets.fill->setChecked(fill || forced_fill);
  widgets.keep->setChecked(!(fill || forced_fill));
  if (one_row) {
    auto* row = new QWidget(parent);
    auto* row_layout = new QHBoxLayout(row);
    row_layout->setContentsMargins(0, 0, 0, 0);
    row_layout->setSpacing(16);
    widgets.keep->setParent(row);
    widgets.fill_row->setParent(row);
    row_layout->addWidget(widgets.keep);
    row_layout->addWidget(widgets.fill_row, 1);
    layout->addWidget(row);
  } else {
    layout->addWidget(widgets.keep);
    layout->addWidget(widgets.fill_row);
  }
  set_transparency_choice_forced_fill(widgets, forced_fill);
  auto* swatch = widgets.swatch;
  auto* fill_radio = widgets.fill;
  auto* keep_radio = widgets.keep;
  QObject::connect(fill_radio, &QRadioButton::toggled, swatch, [swatch, fill_radio, keep_radio, changed](bool) {
    swatch->setEnabled(fill_radio->isChecked() || keep_radio->isHidden());
    if (changed) {
      changed();
    }
  });
  QObject::connect(swatch, &QPushButton::clicked, &picker_parent, [&picker_parent, swatch, changed] {
    // Patchy's own picker (palettes, names, hex), previewed live on the swatch; a cancel
    // puts the previous color back.
    const auto original = export_background_color(*swatch);
    const auto chosen = request_patchy_color(&picker_parent, original, QObject::tr("Export Background Color"),
                                             [swatch](QColor picked) { set_export_background_color(*swatch, picked); });
    set_export_background_color(*swatch, chosen.value_or(original));
    if (changed && chosen.has_value() && *chosen != original) {
      changed();
    }
  });
  return widgets;
}

namespace {
// Set on the Keep transparent radio of a keep_shown_when_forced choice.
constexpr char kTransparencyForcedProperty[] = "patchy.transparencyForced";
constexpr char kTransparencyUserFillProperty[] = "patchy.transparencyUserFill";
}  // namespace

void set_transparency_choice_forced_fill(const TransparencyChoiceWidgets& widgets, bool forced) {
  if (widgets.keep_shown_when_forced) {
    if (widgets.keep->property(kTransparencyForcedProperty).toBool() != forced) {
      // A forced fill only shows Fill with; the user's own choice comes back afterwards.
      const QSignalBlocker block_keep(widgets.keep);
      const QSignalBlocker block_fill(widgets.fill);
      if (forced) {
        widgets.keep->setProperty(kTransparencyUserFillProperty, widgets.fill->isChecked());
        widgets.fill->setChecked(true);
      } else {
        const bool user_fill = widgets.keep->property(kTransparencyUserFillProperty).toBool();
        (user_fill ? widgets.fill : widgets.keep)->setChecked(true);
      }
      widgets.keep->setProperty(kTransparencyForcedProperty, forced);
    }
    widgets.keep->setVisible(true);
    widgets.fill->setVisible(true);
    widgets.keep->setEnabled(!forced);
    widgets.background_label->setVisible(false);
    widgets.swatch->setEnabled(forced || widgets.fill->isChecked());
    return;
  }
  widgets.keep->setVisible(!forced);
  widgets.fill->setVisible(!forced);
  widgets.background_label->setVisible(forced);
  widgets.swatch->setEnabled(forced || widgets.fill->isChecked());
}

bool transparency_choice_fills(const TransparencyChoiceWidgets& widgets) {
  if (widgets.keep->property(kTransparencyForcedProperty).toBool()) {
    return widgets.keep->property(kTransparencyUserFillProperty).toBool();
  }
  return widgets.fill->isChecked();
}

void set_transparency_choice_fills(const TransparencyChoiceWidgets& widgets, bool fill) {
  if (widgets.keep->property(kTransparencyForcedProperty).toBool()) {
    widgets.keep->setProperty(kTransparencyUserFillProperty, fill);
    return;
  }
  (fill ? widgets.fill : widgets.keep)->setChecked(true);
}

QColor transparency_choice_color(const TransparencyChoiceWidgets& widgets) {
  return export_background_color(*widgets.swatch);
}

void set_transparency_choice_color(const TransparencyChoiceWidgets& widgets, QColor color) {
  set_export_background_color(*widgets.swatch, color);
}

bool image_save_options_apply_to_extension(const QString& extension) {
  return is_jpeg_extension(extension) || is_webp_extension(extension) || is_bmp_extension(extension) ||
         is_ico_extension(extension) || is_cur_extension(extension) || is_pdf_extension(extension) ||
         is_jxr_extension(extension) || is_jxl_extension(extension) || is_avif_extension(extension) ||
         is_rttex_extension(extension) || is_dds_extension(extension) || is_jp2_extension(extension);
}

void populate_pdf_image_quality_combo(QComboBox& combo, const QString& current_id) {
  combo.clear();
  combo.addItem(QObject::tr("Lossless (largest file)"), QStringLiteral("lossless"));
  combo.addItem(QObject::tr("High quality JPEG"), QStringLiteral("high"));
  combo.addItem(QObject::tr("Medium quality JPEG"), QStringLiteral("medium"));
  combo.addItem(QObject::tr("Low quality JPEG (smallest file)"), QStringLiteral("low"));
  combo.setToolTip(QObject::tr("How image data is stored in the PDF. Gray pages are written as one channel "
                               "either way. Pages that keep editable shapes or text use a fixed high JPEG "
                               "quality for every lossy choice."));
  int index = combo.findData(current_id);
  if (index < 0) {
    index = combo.findData(QLatin1String(kDefaultPdfImageQualityId));
  }
  combo.setCurrentIndex(std::max(0, index));
}

QString pdf_keep_original_images_label() {
  return QObject::tr("Keep original image data for unchanged PDF pages");
}

QString pdf_keep_original_images_tooltip() {
  return QObject::tr("A page that was imported from a PDF and has not visibly changed is written with the "
                     "image data it came with: no quality loss and the original file size. Unchecked, every "
                     "page is encoded again at the quality above.");
}

QString pdf_searchable_text_label() {
  return QObject::tr("Include recognized text so the PDF can be searched");
}

QString pdf_searchable_text_tooltip() {
  return QObject::tr("The text in the document's Recognized Text groups, shown or hidden, is written invisibly "
                     "over each page image, one line at a time, so a PDF reader can find, select and copy it. "
                     "A match inside a long line is highlighted approximately.");
}

void show_dialog_spin_step_buttons(QAbstractSpinBox* spin) {
  spin->setButtonSymbols(QAbstractSpinBox::UpDownArrows);
  // On the field itself, so the dialog's other fields keep their own look. The edit area
  // already stops at the + button, so the right padding only clears the - button.
  append_themed_style(*spin, dialog_spinbox_button_style() +
                                 ThemedQss(QStringLiteral("QSpinBox, QDoubleSpinBox { padding-right: 30px; }")));
}

QToolButton* add_quality_presets_button(QSpinBox* quality, const QString& object_name) {
  std::vector<SpinPreset> presets;
  for (const auto& preset : web_export_quality_presets()) {
    presets.push_back({QCoreApplication::translate("QObject", preset.name), preset.quality});
  }
  auto* row = quality->parentWidget();
  auto* button = make_spin_presets_button(quality, row, object_name + QStringLiteral("Button"),
                                          object_name + QStringLiteral("Menu"), QObject::tr("Quality presets"),
                                          presets);
  append_themed_style(*button, spin_presets_button_style());
  if (auto* layout = qobject_cast<QBoxLayout*>(row->layout())) {
    // The chevron sits against the field, as its drop-down.
    const auto index = layout->indexOf(quality);
    layout->removeWidget(quality);
    auto* field = new QHBoxLayout();
    field->setContentsMargins(0, 0, 0, 0);
    field->setSpacing(1);
    field->addWidget(quality);
    field->addWidget(button);
    layout->insertLayout(index < 0 ? layout->count() : index, field);
  }
  return button;
}

void reserve_quality_presets_room(QSpinBox* spin) {
  auto* row = spin->parentWidget();
  // A hidden chevron styled like the real one, keeping its size: the same width on every
  // platform and theme without measuring.
  auto* stand_in = new QToolButton(row);
  stand_in->setProperty("spinPresetsButton", true);
  stand_in->setFocusPolicy(Qt::NoFocus);
  append_themed_style(*stand_in, spin_presets_button_style());
  auto policy = stand_in->sizePolicy();
  policy.setRetainSizeWhenHidden(true);
  stand_in->setSizePolicy(policy);
  stand_in->hide();
  if (auto* layout = qobject_cast<QBoxLayout*>(row->layout())) {
    const auto index = layout->indexOf(spin);
    layout->removeWidget(spin);
    auto* field = new QHBoxLayout();
    field->setContentsMargins(0, 0, 0, 0);
    field->setSpacing(1);
    field->addWidget(spin);
    field->addWidget(stand_in);
    layout->insertLayout(index < 0 ? layout->count() : index, field);
  }
}

namespace {

// A save dialog's Quality field: the - and + buttons and the presets chevron (GitHub issue 845).
void add_quality_field_controls(QSpinBox* quality, const QString& presets_object_name) {
  show_dialog_spin_step_buttons(quality);
  (void)add_quality_presets_button(quality, presets_object_name);
}

// A checkbox under the form's fields: the empty label keeps it in the field column, lined up
// with the fields in every language and form style (GitHub issue 845).
void add_form_check_row(QFormLayout* form, QCheckBox* check) { form->addRow(QString(), check); }

// Lossless ignores the quality value, so the whole Quality row goes dead (its label, slider,
// field, - and + and presets chevron) rather than showing a number the file will not use.
// `lossless` answers the current choice; `connect_changes` hooks the returned sync to the
// control that holds it.
void dim_quality_row_while(QDialog& dialog, QFormLayout* form, QWidget* quality_row, std::function<bool()> lossless,
                           const std::function<void(std::function<void()>)>& connect_changes) {
  QWidget* label = form->labelForField(quality_row);
  if (label != nullptr) {
    // The dialog sheet gives labels one color whatever their state.
    append_themed_style(*label, QStringLiteral("QLabel:disabled { color: @text_disabled; }"));
  }
  auto sync = [quality_row, label, lossless = std::move(lossless)] {
    const bool enabled = !lossless();
    quality_row->setEnabled(enabled);
    if (label != nullptr) {
      label->setEnabled(enabled);
    }
  };
  connect_changes(sync);
  sync();
  (void)dialog;
}

void dim_quality_row_while_lossless(QDialog& dialog, QFormLayout* form, QWidget* quality_row, QCheckBox* lossless) {
  dim_quality_row_while(
      dialog, form, quality_row, [lossless] { return lossless->isChecked(); },
      [&dialog, lossless](std::function<void()> sync) {
        QObject::connect(lossless, &QCheckBox::toggled, &dialog, [sync](bool) { sync(); });
      });
}

void dim_quality_row_while_lossless(QDialog& dialog, QFormLayout* form, QWidget* quality_row, QComboBox* compression) {
  dim_quality_row_while(
      dialog, form, quality_row, [compression] { return compression->currentData().toBool(); },
      [&dialog, compression](std::function<void()> sync) {
        QObject::connect(compression, &QComboBox::currentIndexChanged, &dialog, [sync](int) { sync(); });
      });
}

// The patch and dot note of JPEG XL Options, behind an info mark at the left of OK and Cancel
// (GitHub issues 854 and 856). The encoder's patch and dot tools stay off on every save
// (docs/legal-licensing.md); files made elsewhere with them still open normally.
QString jxl_patch_dot_note() {
  return QObject::tr("Patchy does not use JPEG XL's patch and dot coding tools, so images with "
                     "repeated text or small dots can be somewhat larger than with other encoders.");
}

// The form's slider row for a quality-like setting with the - and + buttons, as wide as the
// Quality row above it: the room of Quality's presets chevron keeps the two fields lined up
// (GitHub issue 854).
QSpinBox* add_stepped_slider_row(QFormLayout* form, QWidget* parent, const QString& label,
                                 const QString& slider_name, const QString& spin_name, int minimum, int maximum,
                                 int value) {
  auto* spin = add_dialog_slider_spin_row(form, parent, label, slider_name, spin_name, minimum, maximum, value,
                                          QString(), kQualitySpinWithButtonsWidth, 8);
  show_dialog_spin_step_buttons(spin);
  reserve_quality_presets_room(spin);
  return spin;
}

}  // namespace

QWidget* make_info_marked_form_label(QWidget* parent, const QString& text, const QString& label_object_name,
                                     const QString& mark_object_name, const QString& note) {
  auto* row = new QWidget(parent);
  auto* layout = new QHBoxLayout(row);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(4);
  auto* label = new QLabel(text, row);
  label->setObjectName(label_object_name);
  layout->addWidget(label);
  layout->addWidget(make_info_tip_mark(row, mark_object_name, note, text, /*beside_group_title*/ false), 0,
                    Qt::AlignVCenter);
  row->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
  return row;
}

QComboBox* make_lossless_compression_combo(QWidget* parent, const QString& object_name, bool lossless) {
  auto* combo = new QComboBox(parent);
  combo->setObjectName(object_name);
  combo->addItem(QObject::tr("Lossy (smaller file)"), false);
  combo->addItem(QObject::tr("Lossless (larger file)"), true);
  combo->setCurrentIndex(lossless ? 1 : 0);
  combo->setSizeAdjustPolicy(QComboBox::AdjustToContents);
  combo->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
  return combo;
}

QComboBox* make_png_type_combo(QWidget* parent, const QString& object_name, bool palette) {
  auto* combo = new QComboBox(parent);
  combo->setObjectName(object_name);
  combo->addItem(QObject::tr("Full color"), QStringLiteral("full"));
  combo->addItem(QObject::tr("Palette"), QStringLiteral("palette"));
  combo->setCurrentIndex(palette ? 1 : 0);
  combo->setToolTip(
      QObject::tr("Palette writes up to 256 colors, much smaller for flat graphics, logos and screenshots."));
  return combo;
}

namespace {

constexpr auto kPaletteSourceOptimized = "optimized";
constexpr auto kPaletteSourceCurrent = "current";
constexpr auto kPaletteSourceFile = "file";
constexpr auto kPaletteSourcePresetPrefix = "preset:";

// The Palette row's combo and its remembered choice (PaletteSourceChoice).
std::shared_ptr<PaletteSourceChoice> add_palette_source_row(QFormLayout* form, QWidget* parent, const QString& prefix,
                                                            const PaletteSourceSetup& setup) {
  auto choice = std::make_shared<PaletteSourceChoice>();
  choice->settings_prefix = setup.settings_prefix;
  if (setup.document != nullptr && setup.document->indexed_palette().has_value()) {
    choice->current_colors = setup.document->indexed_palette()->colors;
  }
  auto* combo = new QComboBox(parent);
  combo->setObjectName(prefix + QStringLiteral("PaletteSourceCombo"));
  combo->setToolTip(QObject::tr("The colors the file is written with. Optimized picks them from the image, "
                                "up to Colors; the other choices write their own colors."));
  combo->addItem(QObject::tr("Optimized"), QLatin1String(kPaletteSourceOptimized));
  combo->addItem(QObject::tr("Current palette"), QLatin1String(kPaletteSourceCurrent));
  const int current_row = combo->count() - 1;
  if (choice->current_colors.empty()) {
    if (auto* model = qobject_cast<QStandardItemModel*>(combo->model()); model != nullptr) {
      model->item(current_row)->setEnabled(false);
      model->item(current_row)->setToolTip(
          QObject::tr("This document has no palette yet. Set one in the Palette panel, or open an indexed image."));
    }
  }
  for (const auto& preset : builtin_palette_presets()) {
    combo->addItem(translate_data_text(preset.english_name),
                   QLatin1String(kPaletteSourcePresetPrefix) + QString::fromLatin1(preset.id));
  }
  combo->addItem(QObject::tr("From file..."), QLatin1String(kPaletteSourceFile));
  const int file_row = combo->count() - 1;
  choice->combo = combo;

  const auto stored = app_settings();
  const auto token = stored.value(setup.settings_prefix + QStringLiteral("PaletteSource")).toString();
  int row = 0;
  if (token == QLatin1String(kPaletteSourceCurrent) && !choice->current_colors.empty()) {
    row = current_row;
  } else if (token == QStringLiteral("preset")) {
    row = std::max(0, combo->findData(QLatin1String(kPaletteSourcePresetPrefix) +
                                      stored.value(setup.settings_prefix + QStringLiteral("PalettePreset")).toString()));
  } else if (token == QLatin1String(kPaletteSourceFile)) {
    // A moved or deleted file falls back to Optimized without a message.
    if (const auto loaded =
            read_palette_file_quietly(stored.value(setup.settings_prefix + QStringLiteral("PaletteFile")).toString())) {
      choice->file_colors = loaded->colors;
      choice->file_path = loaded->path;
      combo->setItemText(file_row, QObject::tr("From file: %1").arg(loaded->file_name));
      row = file_row;
    }
  }
  combo->setCurrentIndex(row);
  choice->last_row = row;
  form->addRow(QObject::tr("Palette:"), combo);

  QObject::connect(combo, &QComboBox::activated, combo, [choice, combo, file_row, prefix](int activated) {
    if (activated == file_row) {
      if (const auto loaded =
              prompt_load_palette_file(combo->window(), prefix + QStringLiteral("PaletteLoadFileDialog"))) {
        choice->file_colors = loaded->colors;
        choice->file_path = loaded->path;
        combo->setItemText(file_row, QObject::tr("From file: %1").arg(loaded->file_name));
        // Announce the new colors to everything that follows the combo (Colors, the swatches,
        // the File size estimate): the row was already current before the file loaded.
        {
          const QSignalBlocker blocker(combo);
          combo->setCurrentIndex(0);
        }
        combo->setCurrentIndex(file_row);
      } else if (choice->file_colors.empty()) {
        // Canceled (or unreadable) with no file loaded before: back to the earlier choice.
        combo->setCurrentIndex(choice->last_row);
      }
    }
    choice->last_row = combo->currentIndex();
  });
  return choice;
}

}  // namespace

std::vector<RgbColor> PaletteSourceChoice::colors() const {
  if (combo == nullptr) {
    return {};
  }
  const auto token = combo->currentData().toString();
  if (token == QLatin1String(kPaletteSourceCurrent)) {
    return current_colors;
  }
  if (token == QLatin1String(kPaletteSourceFile)) {
    return file_colors;
  }
  if (token.startsWith(QLatin1String(kPaletteSourcePresetPrefix))) {
    const auto id = token.mid(static_cast<qsizetype>(std::strlen(kPaletteSourcePresetPrefix))).toStdString();
    if (const auto* preset = find_builtin_palette_preset(id); preset != nullptr) {
      return {preset->colors.begin(), preset->colors.end()};
    }
  }
  return {};
}

void PaletteSourceChoice::persist() const {
  if (combo == nullptr) {
    return;
  }
  auto settings = app_settings();
  const auto token = combo->currentData().toString();
  const auto key = [this](const char* name) { return settings_prefix + QLatin1String(name); };
  if (token.startsWith(QLatin1String(kPaletteSourcePresetPrefix))) {
    settings.setValue(key("PaletteSource"), QStringLiteral("preset"));
    settings.setValue(key("PalettePreset"),
                      token.mid(static_cast<qsizetype>(std::strlen(kPaletteSourcePresetPrefix))));
  } else if (token == QLatin1String(kPaletteSourceFile) && !file_path.isEmpty()) {
    settings.setValue(key("PaletteSource"), token);
    settings.setValue(key("PaletteFile"), file_path);
  } else if (token == QLatin1String(kPaletteSourceCurrent)) {
    settings.setValue(key("PaletteSource"), token);
  } else {
    settings.setValue(key("PaletteSource"), QLatin1String(kPaletteSourceOptimized));
  }
}

PaletteColorRows add_palette_color_rows(QFormLayout* form, QWidget* parent, const QString& prefix, int colors,
                                        bool dither, int amount, const PaletteSourceSetup* source) {
  PaletteColorRows rows;
  if (source != nullptr) {
    rows.source = add_palette_source_row(form, parent, prefix, *source);
  }
  rows.colors = add_dialog_slider_spin_row(form, parent, QObject::tr("Colors:"), prefix + QStringLiteral("ColorsSlider"),
                                           prefix + QStringLiteral("ColorsSpin"), 2, 256, colors);
  rows.colors->parentWidget()->setToolTip(
      QObject::tr("The most colors the palette may hold. An image with fewer colors keeps them exactly."));
  if (rows.source != nullptr) {
    // Colors applies only to Optimized; a chosen palette keeps all of its own colors.
    const auto sync_colors = [choice = rows.source, form, colors_row = rows.colors->parentWidget()] {
      const bool optimized = choice->optimized();
      colors_row->setEnabled(optimized);
      if (auto* label = form->labelForField(colors_row); label != nullptr) {
        label->setEnabled(optimized);
      }
    };
    QObject::connect(rows.source->combo, &QComboBox::currentIndexChanged, rows.colors,
                     [sync_colors](int) { sync_colors(); });
    sync_colors();
  }
  auto* dither_row = new QWidget(parent);
  auto* dither_layout = new QHBoxLayout(dither_row);
  dither_layout->setContentsMargins(0, 0, 0, 0);
  dither_layout->setSpacing(8);
  rows.dither = new QComboBox(dither_row);
  rows.dither->setObjectName(prefix + QStringLiteral("DitherCombo"));
  rows.dither->addItem(QObject::tr("None"), QStringLiteral("none"));
  rows.dither->addItem(QObject::tr("Diffusion"), QStringLiteral("diffusion"));
  rows.dither->setCurrentIndex(dither ? 1 : 0);
  rows.dither->setToolTip(QObject::tr("Diffusion mixes neighboring palette colors so gradients band less. "
                                      "It usually makes the file larger."));
  dither_layout->addWidget(rows.dither, 1);
  auto* amount_label = new QLabel(QObject::tr("Amount:"), dither_row);
  dither_layout->addWidget(amount_label);
  auto* amount_spin = new UnitIntSpinBox(SpinUnit::Percent, dither_row);
  amount_spin->setObjectName(prefix + QStringLiteral("DitherAmountSpin"));
  amount_spin->setRange(0, 100);
  amount_spin->setValue(amount);
  configure_dialog_spinbox(amount_spin, 76);
  rows.amount = amount_spin;
  dither_layout->addWidget(amount_spin);
  form->addRow(QObject::tr("Dither:"), dither_row);
  const auto sync_amount = [combo = rows.dither, amount_spin] {
    amount_spin->setEnabled(combo->currentData().toString() == QStringLiteral("diffusion"));
  };
  QObject::connect(rows.dither, &QComboBox::currentIndexChanged, amount_spin, [sync_amount](int) { sync_amount(); });
  sync_amount();
  return rows;
}

namespace {

// The "Animation from visible layers" check of the WebP, JPEG XL and GIF options dialogs for a
// document with frames to offer, a row of their form lined up with the fields above it (GitHub
// issues 854 and 863). Unticked writes one flattened image; it starts ticked only when the
// remembered `mode_key` says "animation" ("flatten" otherwise, the values keep their meaning).
// Without visible layers it disables and the flattened image is forced.
QCheckBox* add_animation_check_row(QFormLayout* form, QDialog& dialog, const QString& prefix,
                                   const QString& mode_key, bool has_visible_frames) {
  auto* animation = new QCheckBox(QObject::tr("Animation from visible layers"), &dialog);
  animation->setObjectName(prefix + QStringLiteral("AnimationCheck"));
  const bool animate =
      has_visible_frames &&
      app_settings().value(mode_key, QStringLiteral("flatten")).toString() == QStringLiteral("animation");
  animation->setChecked(animate);
  animation->setEnabled(has_visible_frames);
  add_form_check_row(form, animation);
  return animation;
}

// The Animation group of the same dialogs: the timing rows, and the explanation of how layers
// become frames behind an info mark by the title (the Animation Preview's Playback group has
// the same mark). Object names `<prefix>AnimationGroup` and `<prefix>AnimationInfoButton`.
QGroupBox* add_animation_group(QVBoxLayout* content, QDialog& dialog, const AnimationTimingControls& timing,
                               const QString& prefix) {
  auto* group = new TitleButtonGroupBox(QObject::tr("Animation"), &dialog);
  group->setObjectName(prefix + QStringLiteral("AnimationGroup"));
  auto* layout = new QVBoxLayout(group);
  layout->setContentsMargins(10, 10, 10, 8);
  layout->addWidget(timing.controls);
  group->set_title_button(make_info_tip_mark(group, prefix + QStringLiteral("AnimationInfoButton"),
                                             animation_explanation_text(timing.kind), QObject::tr("Animation"),
                                             /*beside_group_title*/ true));
  content->addWidget(group);
  return group;
}

// The Animation group shows only while "Animation from visible layers" is ticked, and the
// dialog takes the height its rows need each time (GitHub issue 854). Without the check (an
// animation-only form) it always shows.
void show_animation_group_while_chosen(QDialog& dialog, QGroupBox* group, QCheckBox* animation_check) {
  if (animation_check == nullptr) {
    return;
  }
  group->setVisible(animation_check->isChecked());
  QObject::connect(animation_check, &QCheckBox::toggled, &dialog, [&dialog, group](bool on) {
    group->setVisible(on);
    fit_options_dialog_height(dialog);
  });
}

}  // namespace

ImageSaveOptions load_image_save_option_defaults() {
  auto settings = app_settings();
  ImageSaveOptions options;
  options.jpeg_quality =
      std::clamp(settings.value(QStringLiteral("saveOptions/jpegQuality"), kDefaultJpegQuality).toInt(), 0, 100);
  options.jpeg_progressive =
      settings.value(QStringLiteral("saveOptions/jpegProgressive"), options.jpeg_progressive).toBool();
  options.jpeg_optimize = settings.value(QStringLiteral("saveOptions/jpegOptimize"), options.jpeg_optimize).toBool();
  options.webp_quality =
      std::clamp(settings.value(QStringLiteral("saveOptions/webpQuality"), options.webp_quality).toInt(), 0, 100);
  options.webp_lossless = settings.value(QStringLiteral("saveOptions/webpLossless"), options.webp_lossless).toBool();
  if (settings.contains(QStringLiteral("saveOptions/bmpEncoding"))) {
    options.bmp_encoding =
        bmp_encoding_from_key(settings.value(QStringLiteral("saveOptions/bmpEncoding")).toString(), options.bmp_encoding);
  } else {
    const auto preserve_alpha = settings.value(QStringLiteral("saveOptions/bmpPreserveAlpha"), true).toBool();
    options.bmp_encoding = preserve_alpha ? bmp::BmpEncoding::Rgba32 : bmp::BmpEncoding::Rgb24;
  }
  options.bmp_palette_mode = bmp_palette_mode_from_key(
      settings.value(QStringLiteral("saveOptions/bmpPaletteMode"), bmp_palette_mode_key(options.bmp_palette_mode))
          .toString(),
      options.bmp_palette_mode);
  options.bmp_palette_path = settings.value(QStringLiteral("saveOptions/bmpPalettePath")).toString();
  if (settings.contains(QStringLiteral("saveOptions/icoSizes"))) {
    std::vector<int> sizes;
    const auto stored = settings.value(QStringLiteral("saveOptions/icoSizes")).toString();
    for (const auto& token : stored.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
      bool valid = false;
      const auto size = token.trimmed().toInt(&valid);
      if (valid && std::find(kIcoSizeChoices.begin(), kIcoSizeChoices.end(), size) != kIcoSizeChoices.end() &&
          std::find(sizes.begin(), sizes.end(), size) == sizes.end()) {
        sizes.push_back(size);
      }
    }
    if (!sizes.empty()) {
      std::sort(sizes.begin(), sizes.end());
      options.ico_sizes = std::move(sizes);
    }
  }
  options.ico_resample = ico_resample_from_key(
      settings.value(QStringLiteral("saveOptions/icoResample"), ico_resample_key(options.ico_resample)).toString(),
      options.ico_resample);
  {
    PdfExportOptions pdf_quality;
    apply_pdf_image_compression(stored_pdf_image_compression_id(), stored_pdf_image_level_id(), pdf_quality);
    pdf_quality.downsample_ppi = stored_pdf_downsample_ppi();
    // A named preset decides both; Custom keeps the separate choices read above.
    static_cast<void>(apply_pdf_preset(stored_pdf_preset_id(), pdf_quality));
    options.pdf_lossless = pdf_quality.lossless;
    options.pdf_jpeg_quality = pdf_quality.jpeg_quality;
    options.pdf_jpeg2000 = pdf_quality.jpeg2000;
    options.pdf_downsample_ppi = pdf_quality.downsample_ppi;
  }
  options.pdf_photoshop_layers =
      settings.value(QStringLiteral("saveOptions/pdfKeepLayersForReopening"), options.pdf_photoshop_layers).toBool();
  options.pdf_missing_fonts_as_images =
      settings.value(QStringLiteral("saveOptions/pdfMissingFontsAsImages"), options.pdf_missing_fonts_as_images)
          .toBool();
  options.pdf_keep_original_images =
      settings.value(QStringLiteral("saveOptions/pdfKeepOriginalImages"), options.pdf_keep_original_images).toBool();
  options.pdf_searchable_text =
      settings.value(QStringLiteral("saveOptions/pdfSearchableText"), options.pdf_searchable_text).toBool();
  options.gif_frame_delay_cs = std::clamp(
      settings.value(QStringLiteral("saveOptions/gifFrameDelayCs"), options.gif_frame_delay_cs).toInt(), 0, 0xffff);
  options.animation_frame_delay_ms = std::clamp(
      settings.value(QStringLiteral("saveOptions/animationFrameDelayMs"), options.gif_frame_delay_cs * 10).toInt(),
      0, static_cast<int>(animation::kMaxFrameDelayMs));
  options.animation_keep_earlier_frames =
      settings.value(QStringLiteral("saveOptions/animationKeepEarlierFrames"), options.animation_keep_earlier_frames)
          .toBool();
  options.jxr_quality =
      std::clamp(settings.value(QStringLiteral("saveOptions/jxrQuality"), options.jxr_quality).toInt(), 1, 100);
  options.jxr_lossless = settings.value(QStringLiteral("saveOptions/jxrLossless"), options.jxr_lossless).toBool();
  options.jxl_quality =
      std::clamp(settings.value(QStringLiteral("saveOptions/jxlQuality"), options.jxl_quality).toInt(), 1, 100);
  options.jxl_lossless = settings.value(QStringLiteral("saveOptions/jxlLossless"), options.jxl_lossless).toBool();
  options.jxl_effort =
      std::clamp(settings.value(QStringLiteral("saveOptions/jxlEffort"), options.jxl_effort).toInt(), 1, 9);
  options.jp2_lossless = settings.value(QStringLiteral("saveOptions/jp2Lossless"), options.jp2_lossless).toBool();
  options.jp2_quality =
      std::clamp(settings.value(QStringLiteral("saveOptions/jp2Quality"), options.jp2_quality).toInt(), 1, 100);
  options.avif_quality =
      std::clamp(settings.value(QStringLiteral("saveOptions/avifQuality"), options.avif_quality).toInt(), 0, 100);
  options.avif_lossless = settings.value(QStringLiteral("saveOptions/avifLossless"), options.avif_lossless).toBool();
  options.avif_speed =
      std::clamp(settings.value(QStringLiteral("saveOptions/avifSpeed"), options.avif_speed).toInt(), 0, 10);
  options.rttex_encoding = rttex_encoding_from_key(
      settings.value(QStringLiteral("saveOptions/rttexEncoding"), rttex_encoding_key(options.rttex_encoding))
          .toString(),
      options.rttex_encoding);
  options.rttex_jpeg_quality = std::clamp(
      settings.value(QStringLiteral("saveOptions/rttexJpegQuality"), options.rttex_jpeg_quality).toInt(), 1, 100);
  options.rttex_power_of_two = rttex_power_of_two_from_key(
      settings.value(QStringLiteral("saveOptions/rttexPowerOfTwo"), rttex_power_of_two_key(options.rttex_power_of_two))
          .toString(),
      options.rttex_power_of_two);
  options.rttex_force_square =
      settings.value(QStringLiteral("saveOptions/rttexForceSquare"), options.rttex_force_square).toBool();
  options.rttex_force_alpha =
      settings.value(QStringLiteral("saveOptions/rttexForceAlpha"), options.rttex_force_alpha).toBool();
  options.rttex_compress = settings.value(QStringLiteral("saveOptions/rttexCompress"), options.rttex_compress).toBool();
  options.dds_compression = dds_compression_from_key(
      settings.value(QStringLiteral("saveOptions/ddsCompression"), dds_compression_key(options.dds_compression))
          .toString(),
      options.dds_compression);
  if (settings.contains(QStringLiteral("saveOptions/ddsMipmapMode"))) {
    options.dds_mipmaps = dds_mipmap_choice_from_key(
        settings.value(QStringLiteral("saveOptions/ddsMipmapMode")).toString(), options.dds_mipmaps);
  } else if (settings.value(QStringLiteral("saveOptions/ddsMipmaps"), false).toBool()) {
    // The 1.07 checkbox: a user who had it on keeps generating chains; off becomes Automatic.
    options.dds_mipmaps = dds::MipmapChoice::Generate;
  }
  return options;
}

void save_image_save_option_defaults(const ImageSaveOptions& options) {
  auto settings = app_settings();
  settings.setValue(QStringLiteral("saveOptions/jpegQuality"), std::clamp(options.jpeg_quality, 0, 100));
  settings.setValue(QStringLiteral("saveOptions/jpegProgressive"), options.jpeg_progressive);
  settings.setValue(QStringLiteral("saveOptions/jpegOptimize"), options.jpeg_optimize);
  settings.setValue(QStringLiteral("saveOptions/webpQuality"), std::clamp(options.webp_quality, 0, 100));
  settings.setValue(QStringLiteral("saveOptions/webpLossless"), options.webp_lossless);
  settings.setValue(QStringLiteral("saveOptions/bmpEncoding"), bmp_encoding_key(options.bmp_encoding));
  settings.setValue(QStringLiteral("saveOptions/bmpPaletteMode"), bmp_palette_mode_key(options.bmp_palette_mode));
  if (!options.bmp_palette_path.isEmpty()) {
    settings.setValue(QStringLiteral("saveOptions/bmpPalettePath"), options.bmp_palette_path);
  }
  if (!options.ico_sizes.empty()) {
    QStringList tokens;
    tokens.reserve(static_cast<qsizetype>(options.ico_sizes.size()));
    for (const auto size : options.ico_sizes) {
      tokens.push_back(QString::number(size));
    }
    settings.setValue(QStringLiteral("saveOptions/icoSizes"), tokens.join(QLatin1Char(',')));
  }
  settings.setValue(QStringLiteral("saveOptions/icoResample"), ico_resample_key(options.ico_resample));
  {
    PdfExportOptions pdf_quality;
    pdf_quality.lossless = options.pdf_lossless;
    pdf_quality.jpeg_quality = options.pdf_jpeg_quality;
    pdf_quality.jpeg2000 = options.pdf_jpeg2000;
    store_pdf_image_compression(pdf_image_compression_id(pdf_quality), pdf_image_level_id(pdf_quality));
  }
  settings.setValue(QStringLiteral("saveOptions/pdfMissingFontsAsImages"), options.pdf_missing_fonts_as_images);
  settings.setValue(QStringLiteral("saveOptions/pdfKeepOriginalImages"), options.pdf_keep_original_images);
  settings.setValue(QStringLiteral("saveOptions/pdfSearchableText"), options.pdf_searchable_text);
  settings.setValue(QStringLiteral("saveOptions/gifFrameDelayCs"), std::clamp(options.gif_frame_delay_cs, 0, 0xffff));
  settings.setValue(QStringLiteral("saveOptions/animationFrameDelayMs"), options.animation_frame_delay_ms);
  settings.setValue(QStringLiteral("saveOptions/animationKeepEarlierFrames"), options.animation_keep_earlier_frames);
  settings.setValue(QStringLiteral("saveOptions/jxrQuality"), std::clamp(options.jxr_quality, 1, 100));
  settings.setValue(QStringLiteral("saveOptions/jxrLossless"), options.jxr_lossless);
  settings.setValue(QStringLiteral("saveOptions/jxlQuality"), std::clamp(options.jxl_quality, 1, 100));
  settings.setValue(QStringLiteral("saveOptions/jxlLossless"), options.jxl_lossless);
  settings.setValue(QStringLiteral("saveOptions/jxlEffort"), std::clamp(options.jxl_effort, 1, 9));
  settings.setValue(QStringLiteral("saveOptions/jp2Lossless"), options.jp2_lossless);
  settings.setValue(QStringLiteral("saveOptions/jp2Quality"), std::clamp(options.jp2_quality, 1, 100));
  settings.setValue(QStringLiteral("saveOptions/avifQuality"), std::clamp(options.avif_quality, 0, 100));
  settings.setValue(QStringLiteral("saveOptions/avifLossless"), options.avif_lossless);
  settings.setValue(QStringLiteral("saveOptions/avifSpeed"), std::clamp(options.avif_speed, 0, 10));
  settings.setValue(QStringLiteral("saveOptions/rttexEncoding"), rttex_encoding_key(options.rttex_encoding));
  settings.setValue(QStringLiteral("saveOptions/rttexJpegQuality"), std::clamp(options.rttex_jpeg_quality, 1, 100));
  settings.setValue(QStringLiteral("saveOptions/rttexPowerOfTwo"), rttex_power_of_two_key(options.rttex_power_of_two));
  settings.setValue(QStringLiteral("saveOptions/rttexForceSquare"), options.rttex_force_square);
  settings.setValue(QStringLiteral("saveOptions/rttexForceAlpha"), options.rttex_force_alpha);
  settings.setValue(QStringLiteral("saveOptions/rttexCompress"), options.rttex_compress);
  settings.setValue(QStringLiteral("saveOptions/ddsCompression"), dds_compression_key(options.dds_compression));
  settings.setValue(QStringLiteral("saveOptions/ddsMipmapMode"), dds_mipmap_choice_key(options.dds_mipmaps));
}

namespace {

// The three forms of GIF Options: the single-or-animation radios (Save As and Export As with
// frames), the animated export (Export Layers as Animated GIF) and Export As GIF of a document
// without frames.
enum class GifOptionsForm { Choice, AnimationOnly, Still };
std::optional<ImageSaveOptions> prompt_gif_options(QWidget* parent, ImageSaveOptions options, GifOptionsForm form,
                                                   bool for_export, bool has_visible_frames, QSize document_size,
                                                   const Document* document);

// PNG Options, the dialog of every Export As PNG (docs/web-export.md, "PNG Options"): Type and,
// for Palette, the Palette row (GIF Options' choice of colors) and Export for Web's Colors and
// Dither rows, above the Export section. The last choice
// is kept under saveOptions/png* and read only here, so Save, Save As, the command line and
// scripts keep writing full color whatever was exported last.
std::optional<ImageSaveOptions> prompt_png_export_options(QWidget* parent, ImageSaveOptions options,
                                                          QSize document_size, const Document* document) {
  const auto stored = app_settings();
  // A Palette mode document is always written with its own colors (indexed_png8_image).
  const int own_colors = document != nullptr && document->palette_editing().has_value()
                             ? static_cast<int>(document->palette_editing()->palette.colors.size())
                             : 0;
  QDialog dialog(parent);
  // The name it had as a section-only dialog, which tests and automation look up.
  dialog.setObjectName(QStringLiteral("exportScaleOptionsDialog"));
  auto* content = create_options_dialog_chrome(dialog, QObject::tr("PNG Options"));
  auto* form = new QFormLayout();
  form->setContentsMargins(0, 0, 0, 0);
  form->setHorizontalSpacing(10);
  form->setVerticalSpacing(8);
  auto* type = make_png_type_combo(
      &dialog, QStringLiteral("pngTypeCombo"),
      own_colors > 0 ||
          stored.value(QStringLiteral("saveOptions/pngColors")).toString() == QStringLiteral("palette"));
  type->setEnabled(own_colors == 0);
  form->addRow(QObject::tr("Type:"), type);
  const PaletteSourceSetup source_setup{document, QStringLiteral("saveOptions/png")};
  const auto rows = add_palette_color_rows(
      form, &dialog, QStringLiteral("png"),
      std::clamp(stored.value(QStringLiteral("saveOptions/pngPaletteColors"), 256).toInt(), 2, 256),
      stored.value(QStringLiteral("saveOptions/pngDither")).toString() == QStringLiteral("diffusion"),
      std::clamp(stored.value(QStringLiteral("saveOptions/pngDitherAmount"), 100).toInt(), 0, 100),
      own_colors == 0 ? &source_setup : nullptr);
  for (auto* spin : {rows.colors, rows.amount}) {
    configure_dialog_spinbox(spin, kQualitySpinWithButtonsWidth);
    show_dialog_spin_step_buttons(spin);
  }
  auto* note = new QLabel(own_colors > 0
                              ? QObject::tr("Uses the document's own palette. Colors: %1.").arg(own_colors)
                              : QObject::tr("Pixels under 50% opacity become transparent."),
                          &dialog);
  note->setObjectName(QStringLiteral("pngPaletteNote"));
  note->setWordWrap(true);
  set_themed_style(*note, QStringLiteral("QLabel { color: @hint_text; } QLabel:disabled { color: @text_disabled; }"));
  form->addRow(QString(), note);
  content->addLayout(form);

  const auto quantizes = [type, own_colors] {
    return own_colors == 0 && type->currentData().toString() == QStringLiteral("palette");
  };
  const auto show_rows = [&] {
    const bool palette = quantizes();
    if (rows.source != nullptr) {
      form->setRowVisible(rows.source->combo, palette);
    }
    form->setRowVisible(rows.colors->parentWidget(), palette);
    form->setRowVisible(rows.dither->parentWidget(), palette);
    form->setRowVisible(note, palette || own_colors > 0);
  };
  show_rows();
  auto* size_label = make_file_size_label(dialog, document);
  const auto section = finish_options_dialog(content, dialog, /*for_export*/ true, QStringLiteral("png"),
                                             document_size, nullptr, {size_label});
  QObject::connect(type, &QComboBox::currentIndexChanged, &dialog, [&](int) {
    show_rows();
    fit_options_dialog_height(dialog);
  });
  if (own_colors == 0) {
    // Filled pixels are opaque, so nothing is cut.
    note->setEnabled(!section->fill_transparency->isChecked());
    QObject::connect(section->fill_transparency, &QRadioButton::toggled, note,
                     [note](bool fill) { note->setEnabled(!fill); });
  }
  const auto read = [&, base = options](bool persist) {
    auto current = base;
    current.png_palette = quantizes();
    if (current.png_palette) {
      current.palette_colors = rows.colors->value();
      current.palette_dither = rows.dither->currentData().toString() == QStringLiteral("diffusion");
      current.palette_dither_amount = rows.amount->value();
      current.palette_fixed_colors = rows.source != nullptr ? rows.source->colors() : std::vector<RgbColor>{};
    }
    apply_export_section(current, *section, persist);
    return current;
  };
  start_file_size_estimate(dialog, size_label, document, QStringLiteral("png"), [&] { return read(false); });

  if (exec_dialog(dialog) != QDialog::Accepted) {
    return std::nullopt;
  }
  if (own_colors == 0) {
    auto settings = app_settings();
    settings.setValue(QStringLiteral("saveOptions/pngColors"), type->currentData().toString());
    settings.setValue(QStringLiteral("saveOptions/pngPaletteColors"), rows.colors->value());
    settings.setValue(QStringLiteral("saveOptions/pngDither"), rows.dither->currentData().toString());
    settings.setValue(QStringLiteral("saveOptions/pngDitherAmount"), rows.amount->value());
    if (rows.source != nullptr) {
      rows.source->persist();
    }
  }
  return read(true);
}

}  // namespace

std::optional<ImageSaveOptions> prompt_image_save_options(QWidget* parent, const QString& extension,
                                                          ImageSaveOptions options, bool for_export,
                                                          QSize document_size, const Document* document) {
  reset_export_options(options);
  if (is_jpeg_extension(extension)) {
    QDialog dialog(parent);
    dialog.setObjectName(QStringLiteral("jpegSaveOptionsDialog"));
    auto* content = create_options_dialog_chrome(dialog, QObject::tr("JPEG Options"));

    auto* form = new QFormLayout();
    form->setContentsMargins(0, 0, 0, 0);
    form->setHorizontalSpacing(10);
    form->setVerticalSpacing(8);
    auto* quality_row = new QWidget(&dialog);
    auto* quality_layout = new QHBoxLayout(quality_row);
    quality_layout->setContentsMargins(0, 0, 0, 0);
    quality_layout->setSpacing(8);
    auto* quality_slider = new QSlider(Qt::Horizontal, quality_row);
    quality_slider->setObjectName(QStringLiteral("jpegQualitySlider"));
    quality_slider->setRange(0, 100);
    quality_slider->setValue(std::clamp(options.jpeg_quality, 0, 100));
    quality_slider->setMinimumWidth(160);
    auto* quality = new QSpinBox(quality_row);
    quality->setObjectName(QStringLiteral("jpegQualitySpin"));
    quality->setRange(0, 100);
    quality->setSuffix(percent_suffix());
    quality->setValue(std::clamp(options.jpeg_quality, 0, 100));
    configure_dialog_spinbox(quality, kQualitySpinWithButtonsWidth);
    QObject::connect(quality_slider, &QSlider::valueChanged, quality, &QSpinBox::setValue);
    QObject::connect(quality, &QSpinBox::valueChanged, quality_slider, &QSlider::setValue);
    quality_layout->addWidget(quality_slider, 1);
    quality_layout->addWidget(quality);
    add_quality_field_controls(quality, QStringLiteral("jpegQualityPresets"));
    form->addRow(new QLabel(QObject::tr("Quality:"), &dialog), quality_row);
    content->addLayout(form);

    // Export for Web's JPEG coding, with its wording and tooltips (GitHub issue 845). Both stay
    // off until chosen, so a save keeps the bytes it always wrote.
    auto* progressive = new QCheckBox(QObject::tr("Progressive"), &dialog);
    progressive->setObjectName(QStringLiteral("jpegProgressiveCheck"));
    progressive->setToolTip(QObject::tr("Shows a rough image first while the file loads."));
    progressive->setChecked(options.jpeg_progressive);
    add_form_check_row(form, progressive);
    auto* optimize = new QCheckBox(QObject::tr("Optimize coding"), &dialog);
    optimize->setObjectName(QStringLiteral("jpegOptimizeCheck"));
    optimize->setToolTip(QObject::tr("Makes the file smaller without changing the image."));
    optimize->setChecked(options.jpeg_optimize);
    add_form_check_row(form, optimize);
    auto* size_label = make_file_size_label(dialog, document);
    const auto section =
        finish_options_dialog(content, dialog, for_export, extension, document_size, nullptr, {size_label});
    start_file_size_estimate(dialog, size_label, document, QStringLiteral("jpg"), [&, base = options] {
      auto current = base;
      current.jpeg_quality = quality->value();
      current.jpeg_progressive = progressive->isChecked();
      current.jpeg_optimize = optimize->isChecked();
      if (section.has_value()) {
        apply_export_section(current, *section, /*persist*/ false);
      }
      return current;
    });

    if (exec_dialog(dialog) != QDialog::Accepted) {
      return std::nullopt;
    }
    options.jpeg_quality = quality->value();
    options.jpeg_progressive = progressive->isChecked();
    options.jpeg_optimize = optimize->isChecked();
    if (section.has_value()) {
      apply_export_section(options, *section);
    }
    return options;
  }

  if (is_webp_extension(extension)) {
    QDialog dialog(parent);
    dialog.setObjectName(QStringLiteral("webpSaveOptionsDialog"));
    auto* content = create_options_dialog_chrome(dialog, QObject::tr("WebP Options"));
    dialog.resize(380, 170);
    // The format's settings first, as in the other options dialogs, then what to write
    // (GitHub issue 854).
    auto* form = new QFormLayout();
    form->setContentsMargins(0, 0, 0, 0);
    form->setHorizontalSpacing(10);
    form->setVerticalSpacing(8);
    auto* quality = add_dialog_slider_spin_row(form, &dialog, QObject::tr("Quality:"),
                                               QStringLiteral("webpQualitySlider"), QStringLiteral("webpQualitySpin"),
                                               0, 100, std::clamp(options.webp_quality, 0, 100),
                                               QStringLiteral("%"), kQualitySpinWithButtonsWidth, 8);
    // The - and + buttons and the presets chevron, as JPEG Options has them (GitHub issue 855).
    add_quality_field_controls(quality, QStringLiteral("webpQualityPresets"));
    auto* lossless = new QCheckBox(QObject::tr("Lossless (larger file)"), &dialog);
    lossless->setObjectName(QStringLiteral("webpLosslessCheck"));
    lossless->setChecked(options.webp_lossless);
    add_form_check_row(form, lossless);
    QCheckBox* animation_check = nullptr;
    if (options.offer_animation) {
      animation_check = add_animation_check_row(form, dialog, QStringLiteral("webp"),
                                                QStringLiteral("saveOptions/webpSaveMode"), options.has_visible_frames);
    }
    content->addLayout(form);

    std::optional<AnimationTimingControls> timing;
    if (options.offer_animation || options.webp_animate) {
      timing = create_animation_timing_controls(&dialog, AnimationTimingKind::Webp, QStringLiteral("webp"),
                                                options.animation_frame_delay_ms, options.webp_loop_count,
                                                options.animation_keep_earlier_frames, /*explanation_label*/ false);
      auto* group = add_animation_group(content, dialog, *timing, QStringLiteral("webp"));
      show_animation_group_while_chosen(dialog, group, animation_check);
    }

    auto* size_label = make_file_size_label(dialog, document);
    const auto section =
        finish_options_dialog(content, dialog, for_export, extension, document_size, nullptr, {size_label});
    start_file_size_estimate(dialog, size_label, document, QStringLiteral("webp"), [&, base = options] {
      auto current = base;
      current.webp_quality = quality->value();
      current.webp_lossless = lossless->isChecked();
      if (timing.has_value()) {
        current.webp_animate = animation_check == nullptr || animation_check->isChecked();
        current.animation_frame_delay_ms = animation_timing_delay_ms(*timing);
        current.webp_loop_count = animation_timing_loop_count(*timing);
        current.animation_keep_earlier_frames = timing->keep_earlier_check->isChecked();
      }
      if (section.has_value()) {
        apply_export_section(current, *section, /*persist*/ false);
      }
      return current;
    });

    if (timing.has_value() && !for_export) finish_export_dialog_size(dialog);

    dim_quality_row_while_lossless(dialog, form, quality->parentWidget(), lossless);

    if (exec_dialog(dialog) != QDialog::Accepted) {
      return std::nullopt;
    }
    if (timing.has_value()) {
      options.webp_animate = animation_check == nullptr || animation_check->isChecked();
      options.animation_frame_delay_ms = animation_timing_delay_ms(*timing);
      options.gif_frame_delay_cs = std::min(65535, (options.animation_frame_delay_ms + 5) / 10);
      options.webp_loop_count = animation_timing_loop_count(*timing);
      options.animation_keep_earlier_frames = timing->keep_earlier_check->isChecked();
      if (animation_check != nullptr && options.has_visible_frames) {
        app_settings().setValue(QStringLiteral("saveOptions/webpSaveMode"),
            options.webp_animate ? QStringLiteral("animation") : QStringLiteral("flatten"));
      }
    }
    options.webp_quality = quality->value();
    options.webp_lossless = lossless->isChecked();
    if (section.has_value()) {
      apply_export_section(options, *section);
    }
    return options;
  }

  if (is_jxl_extension(extension)) {
    QDialog dialog(parent);
    dialog.setObjectName(QStringLiteral("jxlSaveOptionsDialog"));
    auto* content = create_options_dialog_chrome(dialog, QObject::tr("JPEG XL Options"));
    dialog.resize(400, 230);
    // GitHub issue 854: Compression, Quality and Effort at the top, as in the JPEG and JPEG 2000
    // dialogs and Export for Web, then what to write.
    auto* form = new QFormLayout();
    form->setContentsMargins(0, 0, 0, 0);
    form->setHorizontalSpacing(10);
    form->setVerticalSpacing(8);
    // Lossy or Lossless as one row (saveOptions/jxlLossless keeps its meaning).
    auto* compression = make_lossless_compression_combo(&dialog, QStringLiteral("jxlCompressionCombo"),
                                                        options.jxl_lossless);
    form->addRow(QObject::tr("Compression:"), compression);
    auto* quality = add_dialog_slider_spin_row(form, &dialog, QObject::tr("Quality:"),
                                               QStringLiteral("jxlQualitySlider"), QStringLiteral("jxlQualitySpin"),
                                               1, 100, std::clamp(options.jxl_quality, 1, 100),
                                               QStringLiteral("%"), kQualitySpinWithButtonsWidth, 8);
    add_quality_field_controls(quality, QStringLiteral("jxlQualityPresets"));
    const auto effort_text = QObject::tr("Higher effort makes smaller files and takes longer to save.");
    auto* effort = add_stepped_slider_row(form, &dialog, QObject::tr("Effort:"), QStringLiteral("jxlEffortSlider"),
                                          QStringLiteral("jxlEffortSpin"), 1, 9, std::clamp(options.jxl_effort, 1, 9));
    effort->setToolTip(effort_text);
    // As tall as the field: a dialog grown for its wrapped notes must not stretch the row and
    // drop the field below its label.
    effort->parentWidget()->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    // What Effort does, in sight rather than only in the tooltip (GitHub issue 845).
    auto* effort_hint = new QLabel(effort_text, &dialog);
    effort_hint->setObjectName(QStringLiteral("jxlEffortHint"));
    effort_hint->setWordWrap(true);
    set_themed_style(*effort_hint, QStringLiteral("color: @hint_text;"));
    form->addRow(QString(), effort_hint);
    QCheckBox* animation_check = nullptr;
    if (options.offer_animation) {
      animation_check = add_animation_check_row(form, dialog, QStringLiteral("jxl"),
                                                QStringLiteral("saveOptions/jxlSaveMode"), options.has_visible_frames);
    }
    content->addLayout(form);

    std::optional<AnimationTimingControls> timing;
    if (options.offer_animation || options.jxl_animate) {
      timing = create_animation_timing_controls(&dialog, AnimationTimingKind::Jxl, QStringLiteral("jxl"),
                                                options.animation_frame_delay_ms, options.jxl_loop_count,
                                                options.animation_keep_earlier_frames, /*explanation_label*/ false);
      auto* group = add_animation_group(content, dialog, *timing, QStringLiteral("jxl"));
      show_animation_group_while_chosen(dialog, group, animation_check);
    }
    // The note on the patch and dot coding tools, which the encoder keeps off on every save
    // (docs/legal-licensing.md), behind an info mark at the left of OK and Cancel, as in AVIF
    // Options (GitHub issue 856).
    auto* note = make_info_tip_mark(&dialog, QStringLiteral("jxlSaveNoteInfoButton"), jxl_patch_dot_note(),
                                    QObject::tr("JPEG XL Options"), /*beside_group_title*/ false);
    auto* size_label = make_file_size_label(dialog, document);
    const auto section =
        finish_options_dialog(content, dialog, for_export, extension, document_size, nullptr, {note, size_label});
    start_file_size_estimate(dialog, size_label, document, QStringLiteral("jxl"), [&, base = options] {
      auto current = base;
      current.jxl_quality = quality->value();
      current.jxl_effort = effort->value();
      current.jxl_lossless = compression->currentData().toBool();
      if (timing.has_value()) {
        current.jxl_animate = animation_check == nullptr || animation_check->isChecked();
        current.animation_frame_delay_ms = animation_timing_delay_ms(*timing);
        current.jxl_loop_count = animation_timing_loop_count(*timing);
        current.animation_keep_earlier_frames = timing->keep_earlier_check->isChecked();
      }
      if (section.has_value()) {
        apply_export_section(current, *section, /*persist*/ false);
      }
      return current;
    });

    if (timing.has_value() && !for_export) finish_export_dialog_size(dialog);

    dim_quality_row_while_lossless(dialog, form, quality->parentWidget(), compression);

    if (exec_dialog(dialog) != QDialog::Accepted) {
      return std::nullopt;
    }
    if (timing.has_value()) {
      options.jxl_animate = animation_check == nullptr || animation_check->isChecked();
      options.animation_frame_delay_ms = animation_timing_delay_ms(*timing);
      options.gif_frame_delay_cs = std::min(65535, (options.animation_frame_delay_ms + 5) / 10);
      options.jxl_loop_count = animation_timing_loop_count(*timing);
      options.animation_keep_earlier_frames = timing->keep_earlier_check->isChecked();
      if (animation_check != nullptr && options.has_visible_frames) {
        app_settings().setValue(QStringLiteral("saveOptions/jxlSaveMode"),
            options.jxl_animate ? QStringLiteral("animation") : QStringLiteral("flatten"));
      }
    }
    options.jxl_quality = quality->value();
    options.jxl_effort = effort->value();
    options.jxl_lossless = compression->currentData().toBool();
    if (section.has_value()) {
      apply_export_section(options, *section);
    }
    return options;
  }

  if (is_jp2_extension(extension)) {
    // JPEG 2000 Options (GitHub issue 845): lossless, the default and what every save wrote
    // before, or a lossy file at a quality (docs/hdr-formats.md).
    QDialog dialog(parent);
    dialog.setObjectName(QStringLiteral("jp2SaveOptionsDialog"));
    auto* content = create_options_dialog_chrome(dialog, QObject::tr("JPEG 2000 Options"));
    dialog.resize(400, 150);
    auto* form = new QFormLayout();
    form->setContentsMargins(0, 0, 0, 0);
    form->setHorizontalSpacing(10);
    form->setVerticalSpacing(8);
    auto* quality = add_dialog_slider_spin_row(form, &dialog, QObject::tr("Quality:"),
                                               QStringLiteral("jp2QualitySlider"), QStringLiteral("jp2QualitySpin"),
                                               1, 100, std::clamp(options.jp2_quality, 1, 100),
                                               QStringLiteral("%"), kQualitySpinWithButtonsWidth, 8);
    add_quality_field_controls(quality, QStringLiteral("jp2QualityPresets"));

    auto* lossless = new QCheckBox(QObject::tr("Lossless (larger file)"), &dialog);
    lossless->setObjectName(QStringLiteral("jp2LosslessCheck"));
    lossless->setChecked(options.jp2_lossless);
    add_form_check_row(form, lossless);
    content->addLayout(form);
    auto* size_label = make_file_size_label(dialog, document);
    const auto section =
        finish_options_dialog(content, dialog, for_export, extension, document_size, nullptr, {size_label});
    start_file_size_estimate(dialog, size_label, document, QStringLiteral("jp2"), [&, base = options] {
      auto current = base;
      current.jp2_quality = quality->value();
      current.jp2_lossless = lossless->isChecked();
      if (section.has_value()) {
        apply_export_section(current, *section, /*persist*/ false);
      }
      return current;
    });

    dim_quality_row_while_lossless(dialog, form, quality->parentWidget(), lossless);

    if (exec_dialog(dialog) != QDialog::Accepted) {
      return std::nullopt;
    }
    options.jp2_quality = quality->value();
    options.jp2_lossless = lossless->isChecked();
    if (section.has_value()) {
      apply_export_section(options, *section);
    }
    return options;
  }

  if (is_avif_extension(extension)) {
    QDialog dialog(parent);
    dialog.setObjectName(QStringLiteral("avifSaveOptionsDialog"));
    auto* content = create_options_dialog_chrome(dialog, QObject::tr("AVIF Options"));
    // No wrapped note under the form any more (GitHub issue 856): the rows and the button row.
    dialog.resize(400, 150);

    auto* form = new QFormLayout();
    form->setContentsMargins(0, 0, 0, 0);
    form->setHorizontalSpacing(10);
    form->setVerticalSpacing(8);
    // GitHub issue 856: Quality with its - and + buttons and presets, and Speed on a slider row
    // like JPEG XL's Effort.
    auto* quality = add_dialog_slider_spin_row(form, &dialog, QObject::tr("Quality:"),
                                               QStringLiteral("avifQualitySlider"), QStringLiteral("avifQualitySpin"),
                                               0, 100, std::clamp(options.avif_quality, 0, 100),
                                               QStringLiteral("%"), kQualitySpinWithButtonsWidth, 8);
    add_quality_field_controls(quality, QStringLiteral("avifQualityPresets"));
    auto* speed = add_stepped_slider_row(form, &dialog, QObject::tr("Speed:"), QStringLiteral("avifSpeedSlider"),
                                         QStringLiteral("avifSpeedSpin"), 0, 10, std::clamp(options.avif_speed, 0, 10));
    speed->setToolTip(QObject::tr("Lower speed makes smaller files and takes longer to save."));
    speed->parentWidget()->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);

    auto* lossless = new QCheckBox(QObject::tr("Lossless (larger file)"), &dialog);
    lossless->setObjectName(QStringLiteral("avifLosslessCheck"));
    lossless->setChecked(options.avif_lossless);
    add_form_check_row(form, lossless);
    content->addLayout(form);

    // The 12-bit note behind an info mark at the left of OK and Cancel (GitHub issue 856).
    auto* note = make_info_tip_mark(&dialog, QStringLiteral("avifSaveNoteInfoButton"),
                                    QObject::tr("AVIF stores at most 12 bits per channel, so a 16-bit document is "
                                                "written with 12-bit samples. Saving a large image can take a while."),
                                    QObject::tr("AVIF Options"), /*beside_group_title*/ false);
    auto* size_label = make_file_size_label(dialog, document);
    const auto section =
        finish_options_dialog(content, dialog, for_export, extension, document_size, nullptr, {note, size_label});
    start_file_size_estimate(dialog, size_label, document, QStringLiteral("avif"), [&, base = options] {
      auto current = base;
      current.avif_quality = quality->value();
      current.avif_speed = speed->value();
      current.avif_lossless = lossless->isChecked();
      if (section.has_value()) {
        apply_export_section(current, *section, /*persist*/ false);
      }
      return current;
    });

    dim_quality_row_while_lossless(dialog, form, quality->parentWidget(), lossless);

    if (exec_dialog(dialog) != QDialog::Accepted) {
      return std::nullopt;
    }
    options.avif_quality = quality->value();
    options.avif_speed = speed->value();
    options.avif_lossless = lossless->isChecked();
    if (section.has_value()) {
      apply_export_section(options, *section);
    }
    return options;
  }

  if (is_jxr_extension(extension)) {
    QDialog dialog(parent);
    dialog.setObjectName(QStringLiteral("jxrSaveOptionsDialog"));
    auto* content = create_options_dialog_chrome(dialog, QObject::tr("JPEG XR Options"));
    dialog.resize(380, 210);

    auto* form = new QFormLayout();
    form->setContentsMargins(0, 0, 0, 0);
    form->setHorizontalSpacing(10);
    form->setVerticalSpacing(8);
    auto* quality_row = new QWidget(&dialog);
    auto* quality_layout = new QHBoxLayout(quality_row);
    quality_layout->setContentsMargins(0, 0, 0, 0);
    quality_layout->setSpacing(8);
    auto* quality_slider = new QSlider(Qt::Horizontal, quality_row);
    quality_slider->setObjectName(QStringLiteral("jxrQualitySlider"));
    quality_slider->setRange(1, 100);
    quality_slider->setValue(std::clamp(options.jxr_quality, 1, 100));
    quality_slider->setMinimumWidth(160);
    auto* quality = new QSpinBox(quality_row);
    quality->setObjectName(QStringLiteral("jxrQualitySpin"));
    quality->setRange(1, 100);
    quality->setSuffix(percent_suffix());
    quality->setValue(std::clamp(options.jxr_quality, 1, 100));
    configure_dialog_spinbox(quality, 88);
    QObject::connect(quality_slider, &QSlider::valueChanged, quality, &QSpinBox::setValue);
    QObject::connect(quality, &QSpinBox::valueChanged, quality_slider, &QSlider::setValue);
    quality_layout->addWidget(quality_slider, 1);
    quality_layout->addWidget(quality);
    form->addRow(new QLabel(QObject::tr("Quality:"), &dialog), quality_row);

    auto* lossless = new QCheckBox(QObject::tr("Lossless (larger file)"), &dialog);
    lossless->setObjectName(QStringLiteral("jxrLosslessCheck"));
    lossless->setChecked(options.jxr_lossless);
    add_form_check_row(form, lossless);
    content->addLayout(form);

    auto* note = new QLabel(
        QObject::tr("JPEG XR is written by the Windows codec. Patchy saves 8 bits per channel, so a file opened "
                    "from an HDR capture is written back as the tone mapped image."),
        &dialog);
    note->setObjectName(QStringLiteral("jxrSaveNote"));
    note->setWordWrap(true);
    content->addWidget(note);
    const auto section = finish_options_dialog(content, dialog, for_export, extension, document_size);

    dim_quality_row_while_lossless(dialog, form, quality_row, lossless);

    if (exec_dialog(dialog) != QDialog::Accepted) {
      return std::nullopt;
    }
    options.jxr_quality = quality->value();
    options.jxr_lossless = lossless->isChecked();
    if (section.has_value()) {
      apply_export_section(options, *section);
    }
    return options;
  }

  if (is_rttex_extension(extension)) {
    QDialog dialog(parent);
    dialog.setObjectName(QStringLiteral("rttexSaveOptionsDialog"));
    auto* content = create_options_dialog_chrome(dialog, QObject::tr("Proton Texture Options"));
    dialog.resize(440, 360);

    auto* form = new QFormLayout();
    form->setContentsMargins(0, 0, 0, 0);
    form->setHorizontalSpacing(10);
    form->setVerticalSpacing(8);

    auto* encoding = new QComboBox(&dialog);
    encoding->setObjectName(QStringLiteral("rttexEncodingCombo"));
    encoding->addItem(QObject::tr("Lossless (8 bits per channel)"), rttex_encoding_key(rttex::Encoding::Rgba8));
    encoding->addItem(QObject::tr("16-bit (RGBA 4444, or RGB 565 without alpha)"),
                      rttex_encoding_key(rttex::Encoding::Rgba4444));
    encoding->addItem(QObject::tr("JPEG (smaller, no alpha)"), rttex_encoding_key(rttex::Encoding::Jpeg));
    encoding->setCurrentIndex(std::max(0, encoding->findData(rttex_encoding_key(options.rttex_encoding))));
    form->addRow(new QLabel(QObject::tr("Encoding:"), &dialog), encoding);

    auto* quality_row = new QWidget(&dialog);
    auto* quality_layout = new QHBoxLayout(quality_row);
    quality_layout->setContentsMargins(0, 0, 0, 0);
    quality_layout->setSpacing(8);
    auto* quality_slider = new QSlider(Qt::Horizontal, quality_row);
    quality_slider->setObjectName(QStringLiteral("rttexJpegQualitySlider"));
    quality_slider->setRange(1, 100);
    quality_slider->setValue(std::clamp(options.rttex_jpeg_quality, 1, 100));
    quality_slider->setMinimumWidth(160);
    auto* quality = new QSpinBox(quality_row);
    quality->setObjectName(QStringLiteral("rttexJpegQualitySpin"));
    quality->setRange(1, 100);
    quality->setSuffix(percent_suffix());
    quality->setValue(std::clamp(options.rttex_jpeg_quality, 1, 100));
    configure_dialog_spinbox(quality, 88);
    QObject::connect(quality_slider, &QSlider::valueChanged, quality, &QSpinBox::setValue);
    QObject::connect(quality, &QSpinBox::valueChanged, quality_slider, &QSlider::setValue);
    quality_layout->addWidget(quality_slider, 1);
    quality_layout->addWidget(quality);
    form->addRow(new QLabel(QObject::tr("JPEG quality:"), &dialog), quality_row);

    auto* power_of_two = new QComboBox(&dialog);
    power_of_two->setObjectName(QStringLiteral("rttexPowerOfTwoCombo"));
    power_of_two->addItem(QObject::tr("Pad to a power of two"), rttex_power_of_two_key(rttex::PowerOfTwo::Pad));
    power_of_two->addItem(QObject::tr("Stretch to a power of two"),
                          rttex_power_of_two_key(rttex::PowerOfTwo::Stretch));
    power_of_two->addItem(QObject::tr("Keep the exact size"), rttex_power_of_two_key(rttex::PowerOfTwo::None));
    power_of_two->setCurrentIndex(
        std::max(0, power_of_two->findData(rttex_power_of_two_key(options.rttex_power_of_two))));
    form->addRow(new QLabel(QObject::tr("Texture size:"), &dialog), power_of_two);
    content->addLayout(form);

    auto* force_square = new QCheckBox(QObject::tr("Force a square texture"), &dialog);
    force_square->setObjectName(QStringLiteral("rttexForceSquareCheck"));
    force_square->setChecked(options.rttex_force_square);
    content->addWidget(force_square);
    auto* force_alpha = new QCheckBox(QObject::tr("Keep the alpha channel even when the image is opaque"), &dialog);
    force_alpha->setObjectName(QStringLiteral("rttexForceAlphaCheck"));
    force_alpha->setChecked(options.rttex_force_alpha);
    content->addWidget(force_alpha);
    auto* compress = new QCheckBox(QObject::tr("Compress (RTPACK zlib container)"), &dialog);
    compress->setObjectName(QStringLiteral("rttexCompressCheck"));
    compress->setChecked(options.rttex_compress);
    content->addWidget(compress);

    auto* note = new QLabel(
        QObject::tr("The texture is padded to a power of two and its true size is recorded in the header, so it "
                    "opens again at the true size. JPEG applies only to images without transparency (RTPack's "
                    "rule): a transparent image is written lossless instead."),
        &dialog);
    note->setObjectName(QStringLiteral("rttexSaveNote"));
    note->setWordWrap(true);
    content->addWidget(note);
    const auto section = finish_options_dialog(content, dialog, for_export, extension, document_size);

    // The quality only feeds the JPEG encoder, so the row goes dead for the other encodings
    // rather than showing a number the file will not use.
    const auto sync_quality_enabled = [quality_row, encoding] {
      quality_row->setEnabled(encoding->currentData().toString() == rttex_encoding_key(rttex::Encoding::Jpeg));
    };
    QObject::connect(encoding, &QComboBox::currentIndexChanged, &dialog,
                     [sync_quality_enabled](int) { sync_quality_enabled(); });
    sync_quality_enabled();

    if (exec_dialog(dialog) != QDialog::Accepted) {
      return std::nullopt;
    }
    options.rttex_encoding = rttex_encoding_from_key(encoding->currentData().toString(), options.rttex_encoding);
    options.rttex_jpeg_quality = quality->value();
    options.rttex_power_of_two =
        rttex_power_of_two_from_key(power_of_two->currentData().toString(), options.rttex_power_of_two);
    options.rttex_force_square = force_square->isChecked();
    options.rttex_force_alpha = force_alpha->isChecked();
    options.rttex_compress = compress->isChecked();
    if (section.has_value()) {
      apply_export_section(options, *section);
    }
    return options;
  }
  if (is_dds_extension(extension)) {
    QDialog dialog(parent);
    dialog.setObjectName(QStringLiteral("ddsSaveOptionsDialog"));
    auto* content = create_options_dialog_chrome(dialog, QObject::tr("DDS Texture Options"));
    dialog.resize(460, 300);

    auto* form = new QFormLayout();
    form->setContentsMargins(0, 0, 0, 0);
    form->setHorizontalSpacing(10);
    form->setVerticalSpacing(8);

    // Both Automatic items name what they resolve to for this document: the opened .dds
    // file's shape when there is one (options.dds_source), the general rule otherwise.
    const auto& source = options.dds_source;
    auto* compression = new QComboBox(&dialog);
    compression->setObjectName(QStringLiteral("ddsCompressionCombo"));
    compression->addItem(source.compression.has_value()
                             ? QObject::tr("Automatic (%1, as the opened file)")
                                   .arg(dds_compression_short_name(*source.compression))
                             : QObject::tr("Automatic (BC1 when opaque, BC3 with transparency)"),
                         dds_compression_key(dds::Compression::Automatic));
    compression->addItem(QObject::tr("Uncompressed 32-bit (A8R8G8B8, lossless)"),
                         dds_compression_key(dds::Compression::Uncompressed));
    compression->addItem(QObject::tr("BC1 / DXT1 (smallest, 1-bit transparency)"),
                         dds_compression_key(dds::Compression::Bc1));
    compression->addItem(QObject::tr("BC3 / DXT5 (compressed, full transparency)"),
                         dds_compression_key(dds::Compression::Bc3));
    compression->addItem(QObject::tr("BC7 (best quality, full transparency, DX10 header)"),
                         dds_compression_key(dds::Compression::Bc7));
    compression->addItem(QObject::tr("BC4 / ATI1 (grayscale, one channel)"), dds_compression_key(dds::Compression::Bc4));
    compression->addItem(QObject::tr("BC5 / ATI2 (red and green channels, normal maps)"),
                         dds_compression_key(dds::Compression::Bc5));
    compression->setCurrentIndex(std::max(0, compression->findData(dds_compression_key(options.dds_compression))));
    form->addRow(new QLabel(QObject::tr("Compression:"), &dialog), compression);

    auto* mipmaps = new QComboBox(&dialog);
    mipmaps->setObjectName(QStringLiteral("ddsMipmapsCombo"));
    mipmaps->addItem(!source.mipmaps.has_value() ? QObject::tr("Automatic (generate mipmaps)")
                     : *source.mipmaps           ? QObject::tr("Automatic (generate, as the opened file)")
                                                 : QObject::tr("Automatic (none, as the opened file)"),
                     dds_mipmap_choice_key(dds::MipmapChoice::Automatic));
    mipmaps->addItem(QObject::tr("Generate mipmaps"), dds_mipmap_choice_key(dds::MipmapChoice::Generate));
    mipmaps->addItem(QObject::tr("No mipmaps"), dds_mipmap_choice_key(dds::MipmapChoice::None));
    mipmaps->setCurrentIndex(std::max(0, mipmaps->findData(dds_mipmap_choice_key(options.dds_mipmaps))));
    auto* mipmaps_row = new QHBoxLayout();
    mipmaps_row->setContentsMargins(0, 0, 0, 0);
    mipmaps_row->setSpacing(8);
    mipmaps_row->addWidget(mipmaps, 1);
    auto* preview_button = new QPushButton(QObject::tr("Preview Mipmaps..."), &dialog);
    preview_button->setObjectName(QStringLiteral("ddsMipmapPreviewButton"));
    preview_button->setToolTip(QObject::tr("Shows every mip level encoded with the chosen compression, decoded "
                                           "the way a game will sample it."));
    preview_button->setAutoDefault(false);
    preview_button->setVisible(document != nullptr);
    mipmaps_row->addWidget(preview_button);
    form->addRow(new QLabel(QObject::tr("Mipmaps:"), &dialog), mipmaps_row);
    content->addLayout(form);
    const auto current_choices = [&] {
      const auto chosen_compression =
          dds_compression_from_key(compression->currentData().toString(), options.dds_compression);
      const auto chosen_mipmaps = dds_mipmap_choice_from_key(mipmaps->currentData().toString(), options.dds_mipmaps);
      return std::pair{dds::resolve_compression(chosen_compression, source),
                       dds::resolve_mipmaps(chosen_mipmaps, source)};
    };
    QObject::connect(preview_button, &QPushButton::clicked, &dialog, [&] {
      if (document == nullptr) {
        return;
      }
      const auto [resolved_compression, mipmaps_written] = current_choices();
      show_dds_mipmap_preview(dialog, *document, resolved_compression, mipmaps_written);
    });

    auto* note = new QLabel(
        QObject::tr("The BC formats are lossy 4x4 block formats. BC1 keeps only 1-bit transparency: pixels below "
                    "50 percent alpha become fully transparent. BC4 stores grayscale only and BC5 the red and green "
                    "channels; both drop transparency. Mipmaps are generated down to 1x1 with a box filter; "
                    "Automatic skips them only for a file opened from .dds that had none."),
        &dialog);
    note->setObjectName(QStringLiteral("ddsSaveNote"));
    note->setWordWrap(true);
    content->addWidget(note);
    const auto section = finish_options_dialog(content, dialog, for_export, extension, document_size);

    if (exec_dialog(dialog) != QDialog::Accepted) {
      return std::nullopt;
    }
    options.dds_compression = dds_compression_from_key(compression->currentData().toString(), options.dds_compression);
    options.dds_mipmaps = dds_mipmap_choice_from_key(mipmaps->currentData().toString(), options.dds_mipmaps);
    if (section.has_value()) {
      apply_export_section(options, *section);
    }
    return options;
  }

  if (is_ico_extension(extension) || is_cur_extension(extension)) {
    const bool cursor = is_cur_extension(extension);
    QDialog dialog(parent);
    dialog.setObjectName(cursor ? QStringLiteral("curSaveOptionsDialog") : QStringLiteral("icoSaveOptionsDialog"));
    auto* content =
        create_options_dialog_chrome(dialog, cursor ? QObject::tr("Cursor Options") : QObject::tr("Icon Options"));
    dialog.resize(360, cursor ? 330 : 280);
    // No scale combo here: the size checkboxes fully define an icon's output dimensions.

    auto* sizes_group = new QGroupBox(QObject::tr("Sizes"), &dialog);
    auto* sizes_layout = new QVBoxLayout(sizes_group);
    sizes_layout->setContentsMargins(10, 8, 10, 8);
    sizes_layout->setSpacing(4);
    std::vector<QCheckBox*> size_checks;
    std::vector<int> size_choices(kIcoSizeChoices.begin(), kIcoSizeChoices.end());
    for (const auto size : options.ico_sizes) {
      if (std::find(size_choices.begin(), size_choices.end(), size) == size_choices.end()) size_choices.push_back(size);
    }
    std::sort(size_choices.begin(), size_choices.end());
    for (const auto size : size_choices) {
      auto* check = new QCheckBox(QStringLiteral("%1 x %1").arg(size), sizes_group);
      check->setObjectName(QStringLiteral("icoSize%1Check").arg(size));
      check->setChecked(std::find(options.ico_sizes.begin(), options.ico_sizes.end(), size) !=
                        options.ico_sizes.end());
      sizes_layout->addWidget(check);
      size_checks.push_back(check);
    }
    content->addWidget(sizes_group);

    auto* form = new QFormLayout();
    form->setContentsMargins(0, 0, 0, 0);
    form->setHorizontalSpacing(10);
    form->setVerticalSpacing(8);
    auto* resample = new QComboBox(&dialog);
    resample->setObjectName(QStringLiteral("icoResampleCombo"));
    resample->addItem(QObject::tr("Auto (recommended)"), static_cast<int>(IcoResample::Auto));
    resample->addItem(QObject::tr("Nearest neighbor"), static_cast<int>(IcoResample::Nearest));
    resample->addItem(QObject::tr("Smooth"), static_cast<int>(IcoResample::Smooth));
    resample->setCurrentIndex(std::max(0, resample->findData(static_cast<int>(options.ico_resample))));
    form->addRow(new QLabel(QObject::tr("Scaling:"), &dialog), resample);

    QSpinBox* hotspot_x = nullptr;
    QSpinBox* hotspot_y = nullptr;
    if (cursor) {
      hotspot_x = new QSpinBox(&dialog);
      hotspot_x->setObjectName(QStringLiteral("curHotspotXSpin"));
      hotspot_x->setRange(0, 255);
      hotspot_x->setValue(std::clamp(options.cur_hotspot_x, 0, 255));
      configure_dialog_spinbox(hotspot_x, 88);
      hotspot_y = new QSpinBox(&dialog);
      hotspot_y->setObjectName(QStringLiteral("curHotspotYSpin"));
      hotspot_y->setRange(0, 255);
      hotspot_y->setValue(std::clamp(options.cur_hotspot_y, 0, 255));
      configure_dialog_spinbox(hotspot_y, 88);
      form->addRow(new QLabel(QObject::tr("Hotspot X:"), &dialog), hotspot_x);
      form->addRow(new QLabel(QObject::tr("Hotspot Y:"), &dialog), hotspot_y);
      auto* hint = new QLabel(QObject::tr("Hotspot is in pixels of the largest size; smaller sizes scale it."),
                              &dialog);
      hint->setWordWrap(true);
      form->addRow(hint);
    }
    content->addLayout(form);

    auto* buttons = add_dialog_buttons(content, dialog);
    auto* ok_button = buttons->button(QDialogButtonBox::Ok);
    const auto update_ok = [size_checks, ok_button] {
      if (ok_button == nullptr) {
        return;
      }
      const bool any = std::any_of(size_checks.begin(), size_checks.end(),
                                   [](const QCheckBox* check) { return check->isChecked(); });
      ok_button->setEnabled(any);
    };
    for (auto* check : size_checks) {
      QObject::connect(check, &QCheckBox::toggled, &dialog, [update_ok](bool) { update_ok(); });
    }
    update_ok();

    if (exec_dialog(dialog) != QDialog::Accepted) {
      return std::nullopt;
    }
    options.ico_sizes.clear();
    for (std::size_t i = 0; i < size_choices.size(); ++i) {
      if (size_checks[i]->isChecked()) {
        options.ico_sizes.push_back(size_choices[i]);
      }
    }
    options.ico_resample = static_cast<IcoResample>(resample->currentData().toInt());
    if (cursor) {
      if (hotspot_x->value() != options.cur_hotspot_x || hotspot_y->value() != options.cur_hotspot_y) {
        options.cur_preserve_layer_hotspots = false;
      }
      options.cur_hotspot_x = hotspot_x->value();
      options.cur_hotspot_y = hotspot_y->value();
    }
    return options;
  }

  if (is_bmp_extension(extension)) {
    QDialog dialog(parent);
    dialog.setObjectName(QStringLiteral("bmpSaveOptionsDialog"));
    auto* content = create_options_dialog_chrome(dialog, QObject::tr("BMP Options"));
    dialog.resize(420, 360);

    auto* depth_group = new QGroupBox(QObject::tr("Color depth"), &dialog);
    auto* depth_layout = new QVBoxLayout(depth_group);
    depth_layout->setContentsMargins(10, 8, 10, 8);
    depth_layout->setSpacing(4);
    auto* depth_buttons = new QButtonGroup(depth_group);
    const std::vector<std::pair<bmp::BmpEncoding, QString>> depth_choices = {
        {bmp::BmpEncoding::Rgba32, QObject::tr("32-bit with alpha")},
        {bmp::BmpEncoding::Rgb24, QObject::tr("24-bit RGB")},
        {bmp::BmpEncoding::Indexed8, QObject::tr("8-bit indexed")},
        {bmp::BmpEncoding::Indexed4, QObject::tr("4-bit indexed")},
        {bmp::BmpEncoding::Indexed2, QObject::tr("2-bit indexed (compatibility)")},
    };
    for (const auto& [encoding, label] : depth_choices) {
      auto* button = new QRadioButton(label, depth_group);
      QString object_name;
      switch (encoding) {
        case bmp::BmpEncoding::Rgba32:
          object_name = QStringLiteral("bmpEncodingRgba32Radio");
          break;
        case bmp::BmpEncoding::Rgb24:
          object_name = QStringLiteral("bmpEncodingRgb24Radio");
          break;
        case bmp::BmpEncoding::Indexed8:
          object_name = QStringLiteral("bmpEncodingIndexed8Radio");
          break;
        case bmp::BmpEncoding::Indexed4:
          object_name = QStringLiteral("bmpEncodingIndexed4Radio");
          break;
        case bmp::BmpEncoding::Indexed2:
          object_name = QStringLiteral("bmpEncodingIndexed2Radio");
          break;
      }
      button->setObjectName(object_name);
      depth_buttons->addButton(button, static_cast<int>(encoding));
      depth_layout->addWidget(button);
      if (encoding == options.bmp_encoding) {
        button->setChecked(true);
      }
    }
    if (depth_buttons->checkedButton() == nullptr) {
      depth_buttons->button(static_cast<int>(bmp::BmpEncoding::Rgba32))->setChecked(true);
    }
    content->addWidget(depth_group);

    auto* palette_group = new QGroupBox(QObject::tr("Indexed colors"), &dialog);
    auto* palette_layout = new QVBoxLayout(palette_group);
    palette_layout->setContentsMargins(10, 8, 10, 8);
    palette_layout->setSpacing(6);
    auto* palette_buttons = new QButtonGroup(palette_group);
    auto* exact_palette = new QRadioButton(QObject::tr("Exact colors"), palette_group);
    exact_palette->setObjectName(QStringLiteral("bmpPaletteExactRadio"));
    auto* quantize_palette = new QRadioButton(QObject::tr("Reduce colors automatically"), palette_group);
    quantize_palette->setObjectName(QStringLiteral("bmpPaletteQuantizeRadio"));
    auto* file_palette = new QRadioButton(QObject::tr("Use palette file"), palette_group);
    file_palette->setObjectName(QStringLiteral("bmpPaletteFileRadio"));
    palette_buttons->addButton(exact_palette, static_cast<int>(bmp::BmpPaletteMode::Exact));
    palette_buttons->addButton(quantize_palette, static_cast<int>(bmp::BmpPaletteMode::Quantize));
    palette_buttons->addButton(file_palette, static_cast<int>(bmp::BmpPaletteMode::PaletteFile));
    palette_layout->addWidget(exact_palette);
    palette_layout->addWidget(quantize_palette);
    palette_layout->addWidget(file_palette);
    if (auto* selected_palette_mode = palette_buttons->button(static_cast<int>(options.bmp_palette_mode))) {
      selected_palette_mode->setChecked(true);
    }
    if (palette_buttons->checkedButton() == nullptr) {
      exact_palette->setChecked(true);
    }

    auto* palette_row = new QWidget(palette_group);
    palette_row->setObjectName(QStringLiteral("bmpPalettePathRow"));
    auto* palette_row_layout = new QHBoxLayout(palette_row);
    palette_row_layout->setContentsMargins(0, 0, 0, 0);
    palette_row_layout->setSpacing(8);
    auto* palette_path = new QLineEdit(options.bmp_palette_path, palette_row);
    palette_path->setObjectName(QStringLiteral("bmpPalettePathEdit"));
    auto* browse_palette = new QPushButton(QObject::tr("Browse..."), palette_row);
    browse_palette->setObjectName(QStringLiteral("bmpPaletteBrowseButton"));
    palette_row_layout->addWidget(palette_path, 1);
    palette_row_layout->addWidget(browse_palette);
    palette_layout->addWidget(palette_row);
    content->addWidget(palette_group);

    QDialogButtonBox* buttons = nullptr;
    const auto section = finish_options_dialog(content, dialog, for_export, extension, document_size, &buttons);
    auto* ok_button = buttons->button(QDialogButtonBox::Ok);

    const auto selected_encoding = [depth_buttons] {
      return static_cast<bmp::BmpEncoding>(depth_buttons->checkedId());
    };
    const auto selected_palette_mode = [palette_buttons] {
      return static_cast<bmp::BmpPaletteMode>(palette_buttons->checkedId());
    };
    const auto update_palette_state = [=] {
      const auto encoding = selected_encoding();
      const auto indexed = bmp_encoding_is_indexed(encoding);
      const auto accepts_file = bmp_encoding_accepts_palette_file(encoding);
      palette_group->setEnabled(true);
      exact_palette->setEnabled(indexed);
      quantize_palette->setEnabled(indexed);
      file_palette->setEnabled(indexed && accepts_file);
      if (!indexed) {
        exact_palette->setChecked(true);
      } else if (!accepts_file && file_palette->isChecked()) {
        exact_palette->setChecked(true);
      }
      const auto use_file = indexed && accepts_file && selected_palette_mode() == bmp::BmpPaletteMode::PaletteFile;
      palette_path->setEnabled(use_file);
      browse_palette->setEnabled(true);
      if (ok_button != nullptr) {
        ok_button->setEnabled(!use_file || !palette_path->text().trimmed().isEmpty());
      }
    };
    QObject::connect(depth_buttons, &QButtonGroup::idClicked, &dialog, [update_palette_state](int) {
      update_palette_state();
    });
    QObject::connect(palette_buttons, &QButtonGroup::idClicked, &dialog, [update_palette_state](int) {
      update_palette_state();
    });
    QObject::connect(palette_path, &QLineEdit::textChanged, &dialog,
                     [update_palette_state](const QString&) { update_palette_state(); });
    QObject::connect(browse_palette, &QPushButton::clicked, &dialog,
                     [&dialog, depth_buttons, file_palette, palette_path, update_palette_state] {
      if (auto* indexed8 = depth_buttons->button(static_cast<int>(bmp::BmpEncoding::Indexed8))) {
        indexed8->setChecked(true);
      }
      file_palette->setChecked(true);
      update_palette_state();
      const auto path = get_open_file_name(&dialog, QObject::tr("Choose Palette"), palette_path->text(),
                                           QObject::tr("Palette Files (*.bmp *.pal);;All Files (*.*)"), nullptr,
                                           QStringLiteral("bmpChoosePaletteFileDialog"));
      if (!path.isEmpty()) {
        palette_path->setText(path);
      }
    });
    update_palette_state();

    if (exec_dialog(dialog) != QDialog::Accepted) {
      return std::nullopt;
    }
    options.bmp_encoding = selected_encoding();
    options.bmp_palette_mode = selected_palette_mode();
    if (!bmp_encoding_is_indexed(options.bmp_encoding)) {
      options.bmp_palette_mode = bmp::BmpPaletteMode::Exact;
    } else if (!bmp_encoding_accepts_palette_file(options.bmp_encoding) &&
               options.bmp_palette_mode == bmp::BmpPaletteMode::PaletteFile) {
      options.bmp_palette_mode = bmp::BmpPaletteMode::Exact;
    }
    options.bmp_palette_path = palette_path->text().trimmed();
    if (section.has_value()) {
      apply_export_section(options, *section);
    }
    return options;
  }

  if (is_pdf_extension(extension)) {
    QDialog dialog(parent);
    dialog.setObjectName(QStringLiteral("pdfSaveOptionsDialog"));
    auto* content = create_options_dialog_chrome(dialog, QObject::tr("PDF Options"));

    auto* quality_row = new QHBoxLayout();
    auto* quality_label = new QLabel(QObject::tr("Image quality:"), &dialog);
    auto* quality = new QComboBox(&dialog);
    quality->setObjectName(QStringLiteral("pdfImageQualityCombo"));
    populate_pdf_image_quality_combo(*quality, pdf_image_quality_id(options.pdf_lossless, options.pdf_jpeg_quality));
    quality_label->setBuddy(quality);
    quality_row->addWidget(quality_label);
    quality_row->addWidget(quality, 1);
    content->addLayout(quality_row);

    // Only a document that came out of a PDF as one image per page has original data to
    // keep; everywhere else the checkbox would be a question about nothing.
    auto* keep_original = new QCheckBox(pdf_keep_original_images_label(), &dialog);
    keep_original->setObjectName(QStringLiteral("pdfKeepOriginalCheck"));
    keep_original->setChecked(options.pdf_keep_original_images);
    keep_original->setToolTip(pdf_keep_original_images_tooltip());
    keep_original->setVisible(options.pdf_original_image_data_available);
    content->addWidget(keep_original);

    auto* searchable_text = new QCheckBox(pdf_searchable_text_label(), &dialog);
    searchable_text->setObjectName(QStringLiteral("pdfSearchableTextCheck"));
    searchable_text->setChecked(options.pdf_searchable_text);
    searchable_text->setToolTip(pdf_searchable_text_tooltip());
    searchable_text->setVisible(options.pdf_recognized_text_available);
    content->addWidget(searchable_text);

    // What a page is: each artboard (Photoshop's Artboards to PDF), each top-level group
    // (a PDF imported as page folders goes back page by page), or the whole canvas. Only
    // asked of a document that has artboards or groups.
    auto* pages_row = new QWidget(&dialog);
    auto* pages_layout = new QHBoxLayout(pages_row);
    pages_layout->setContentsMargins(0, 0, 0, 0);
    auto* pages_label = new QLabel(QObject::tr("Pages:"), pages_row);
    auto* pages = new QComboBox(pages_row);
    pages->setObjectName(QStringLiteral("pdfPagesCombo"));
    if (options.pdf_artboards_available) {
      pages->addItem(QObject::tr("One page per artboard"), QStringLiteral("artboards"));
    }
    if (options.pdf_groups_available) {
      pages->addItem(QObject::tr("One page per top-level group"), QStringLiteral("groups"));
    }
    pages->addItem(QObject::tr("One page of the whole canvas"), QStringLiteral("canvas"));
    pages->setCurrentIndex(std::max(0, pages->findData(options.pdf_pages)));
    pages->setToolTip(QObject::tr("Artboard and group pages each take their own size; hidden groups are pages too."));
    pages_label->setBuddy(pages);
    pages_layout->addWidget(pages_label);
    pages_layout->addWidget(pages, 1);
    pages_row->setVisible(options.pdf_artboards_available || options.pdf_groups_available);
    content->addWidget(pages_row);

    // Editable layers (decided before this dialog by MainWindow::resolve_pdf_layer_choice:
    // the flatten-or-keep question or the remembered policy) trade fidelity for
    // structure, which the banner says out loud while the choice is on.
    auto* editable_warning = new QLabel(
        QObject::tr("Layers are kept as editable objects (paths, text, images). The PDF may not look exactly "
                    "like the canvas: adjustment layers, layer styles, and clipping masks have no editable "
                    "PDF form here and are flattened into images where needed."),
        &dialog);
    editable_warning->setObjectName(QStringLiteral("pdfEditableLayersWarning"));
    editable_warning->setWordWrap(true);
    editable_warning->setProperty("warningBanner", true);
    set_themed_style(*editable_warning,
                     QStringLiteral("QLabel#pdfEditableLayersWarning { background: @warning_banner_bg; border: "
                                    "1px solid @warning_banner_border; border-radius: 3px; "
                                    "color: @warning_banner_text; padding: 7px 9px; }"));
    content->addWidget(editable_warning);

    // Editable layers draw text whose font is missing in a substitute face so it stays
    // editable; this asks for the layer's pixels instead, which look right but are an image.
    auto* missing_fonts_as_images = new QCheckBox(
        QObject::tr("When a font is missing, export that text as an image instead of substituting a font"),
        &dialog);
    missing_fonts_as_images->setObjectName(QStringLiteral("pdfMissingFontsAsImagesCheck"));
    missing_fonts_as_images->setChecked(options.pdf_missing_fonts_as_images);
    missing_fonts_as_images->setToolTip(
        QObject::tr("Unchecked, text in a font that is not installed is written as editable text in a "
                    "substitute font, so it can look different from the canvas. Checked, that text is "
                    "written as an image of the layer's pixels instead."));
    content->addWidget(missing_fonts_as_images);

    auto* page_note = new QLabel(
        QObject::tr("The page is sized from the document's resolution, so it prints at the image's own size."),
        &dialog);
    page_note->setObjectName(QStringLiteral("pdfPageSizeNote"));
    page_note->setWordWrap(true);
    content->addWidget(page_note);
    const auto section = finish_options_dialog(content, dialog, for_export, extension, document_size);

    const bool keep_layers = options.pdf_editable_layers;
    editable_warning->setVisible(keep_layers);
    missing_fonts_as_images->setVisible(keep_layers);
    if (section.has_value()) {
      // Vectors and text scale with the page; the pixel transforms (resize, scale, trim,
      // background fill) only apply to the flattened image.
      section->transform_section->setEnabled(!keep_layers);
      if (section->color_combo != nullptr && keep_layers) {
        // Editable layers go through Qt's PDF engine, which writes RGB only.
        section->color_combo->setCurrentIndex(0);
        section->color_combo->setEnabled(false);
        section->black_ink_only_check->setEnabled(false);
      }
    }

    if (exec_dialog(dialog) != QDialog::Accepted) {
      return std::nullopt;
    }
    {
      PdfExportOptions pdf_quality;
      apply_pdf_image_quality(quality->currentData().toString(), pdf_quality);
      options.pdf_lossless = pdf_quality.lossless;
      options.pdf_jpeg_quality = pdf_quality.jpeg_quality;
      // This combo's lossy choices name JPEG.
      options.pdf_jpeg2000 = false;
    }
    // This dialog (sprite sheets, image sequences) offers no presets: its pages keep every
    // pixel, and the layers-for-reopening and password choices are PDF Options' alone.
    options.pdf_downsample_ppi = 0;
    options.pdf_photoshop_layers = false;
    options.pdf_open_password.clear();
    if (options.pdf_original_image_data_available) {
      options.pdf_keep_original_images = keep_original->isChecked();
    }
    if (options.pdf_recognized_text_available) {
      options.pdf_searchable_text = searchable_text->isChecked();
    }
    if (options.pdf_artboards_available || options.pdf_groups_available) {
      options.pdf_pages = pages->currentData().toString();
    }
    if (keep_layers) {
      options.pdf_missing_fonts_as_images = missing_fonts_as_images->isChecked();
    }
    if (section.has_value()) {
      // A disabled section leaves every transform at its default and persists none of them.
      apply_export_section(options, *section);
    }
    return options;
  }

  // Export As PNG (GitHub issue 855); Save and Save As write full color without a dialog.
  if (for_export && extension.compare(QStringLiteral("png"), Qt::CaseInsensitive) == 0) {
    return prompt_png_export_options(parent, std::move(options), document_size, document);
  }

  // Export As GIF without frames: GIF Options' Colors and Dither (GitHub issue 863). Save and
  // Save As of such a document write 256 colors without a dialog.
  if (for_export && extension.compare(QStringLiteral("gif"), Qt::CaseInsensitive) == 0) {
    return prompt_gif_options(parent, std::move(options), GifOptionsForm::Still, /*for_export*/ true,
                              /*has_visible_frames*/ false, document_size, document);
  }

  // Formats with no format-specific options still get the shared Export section.
  if (for_export && !is_ico_extension(extension) && !is_cur_extension(extension)) {
    QDialog dialog(parent);
    dialog.setObjectName(QStringLiteral("exportScaleOptionsDialog"));
    auto* content = create_options_dialog_chrome(dialog, QObject::tr("Export Options"));
    const auto section = finish_options_dialog(content, dialog, /*for_export*/ true, extension, document_size);
    if (exec_dialog(dialog) != QDialog::Accepted) {
      return std::nullopt;
    }
    apply_export_section(options, *section);
    return options;
  }

  return options;
}

std::optional<ImageSaveOptions> prompt_tiff_save_options(QWidget* parent, ImageSaveOptions options) {
  QDialog dialog(parent);
  dialog.setObjectName(QStringLiteral("tiffSaveOptionsDialog"));
  auto* content = create_options_dialog_chrome(dialog, QObject::tr("TIFF Options"));
  dialog.resize(420, 170);
  auto* layers = new QCheckBox(QObject::tr("Keep layers"), &dialog);
  layers->setObjectName(QStringLiteral("tiffLayersCheck"));
  layers->setChecked(options.tiff_layers.value_or(true));
  content->addWidget(layers);
  (void)add_export_hint(content, &dialog,
                        QObject::tr("Photoshop and Patchy open the layers; other apps show the flattened image. "
                                    "Without layers, Patchy saves a flattened copy and this document keeps its "
                                    "layers."),
                        QStringLiteral("tiffLayersHint"));
  (void)finish_options_dialog(content, dialog, /*for_export*/ false, QStringLiteral("tif"), QSize());
  if (exec_dialog(dialog) != QDialog::Accepted) {
    return std::nullopt;
  }
  options.tiff_layers = layers->isChecked();
  return options;
}

namespace {

// GIF Options (GitHub issue 863): Export for Web's GIF rows, Colors, Dither with its Amount and
// the Palette swatches, at the top, above the single-or-animation radios. The swatches show the
// colors of the GIF the File size estimate encodes (no encode of their own), the first frame's
// for an animation. The Palette row above Colors (PaletteSourceChoice, a GitHub issue 863
// follow-up) picks Optimized or a fixed palette. The choice is kept as
// saveOptions/gifPaletteColors (256), saveOptions/gifDither (`none`, `diffusion`),
// saveOptions/gifDitherAmount (100) and the saveOptions/gifPalette* keys, read only here (never
// load_image_save_option_defaults), so a save without this dialog, --export and scripts keep
// writing 256 optimized colors without dither. A Palette mode document is written with its
// own palette: a note gives its color count instead of the Colors and Dither rows, and nothing
// is remembered. `form` Still is Export As GIF of a document without frames: no radios and no
// Animation group.
std::optional<ImageSaveOptions> prompt_gif_options(QWidget* parent, ImageSaveOptions options, GifOptionsForm form,
                                                   bool for_export, bool has_visible_frames, QSize document_size,
                                                   const Document* document) {
  reset_export_options(options);
  const auto stored = app_settings();
  const int own_colors = document != nullptr && document->palette_editing().has_value()
                             ? static_cast<int>(document->palette_editing()->palette.colors.size())
                             : 0;
  QDialog dialog(parent);
  dialog.setObjectName(QStringLiteral("gifSaveOptionsDialog"));
  auto* content = create_options_dialog_chrome(dialog, form == GifOptionsForm::AnimationOnly
                                                           ? QObject::tr("Animated GIF Options")
                                                           : QObject::tr("GIF Options"));
  dialog.resize(380, form == GifOptionsForm::Choice ? 280 : 230);

  auto* form_layout = new QFormLayout();
  form_layout->setContentsMargins(0, 0, 0, 0);
  form_layout->setHorizontalSpacing(10);
  form_layout->setVerticalSpacing(8);
  const PaletteSourceSetup source_setup{document, QStringLiteral("saveOptions/gif")};
  const auto rows = add_palette_color_rows(
      form_layout, &dialog, QStringLiteral("gif"),
      std::clamp(stored.value(QStringLiteral("saveOptions/gifPaletteColors"), 256).toInt(), 2, 256),
      stored.value(QStringLiteral("saveOptions/gifDither")).toString() == QStringLiteral("diffusion"),
      std::clamp(stored.value(QStringLiteral("saveOptions/gifDitherAmount"), 100).toInt(), 0, 100),
      own_colors == 0 ? &source_setup : nullptr);
  // The most colors the file may use: Colors for Optimized, else the chosen palette's own.
  const auto palette_room = [&rows] {
    if (rows.source != nullptr && !rows.source->optimized()) {
      return std::min(256, static_cast<int>(rows.source->colors().size()));
    }
    return rows.colors->value();
  };
  for (auto* spin : {rows.colors, rows.amount}) {
    configure_dialog_spinbox(spin, kQualitySpinWithButtonsWidth);
    show_dialog_spin_step_buttons(spin);
  }
  if (own_colors > 0) {
    form_layout->setRowVisible(rows.colors->parentWidget(), false);
    form_layout->setRowVisible(rows.dither->parentWidget(), false);
    auto* note = new QLabel(QObject::tr("Uses the document's own palette. Colors: %1.").arg(own_colors), &dialog);
    note->setObjectName(QStringLiteral("gifPaletteNote"));
    note->setWordWrap(true);
    set_themed_style(*note, QStringLiteral("QLabel { color: @hint_text; }"));
    form_layout->addRow(QString(), note);
  }
  auto* size_label = make_file_size_label(dialog, document);
  // Without a document (Export Layers to Files and the like) nothing is encoded to show.
  PaletteSwatches* swatches = nullptr;
  if (size_label != nullptr) {
    swatches = add_palette_swatches_row(form_layout, &dialog, QStringLiteral("gif"));
    // Beside the Palette row, the swatches are its preview, not a second "Palette:".
    if (auto* label = qobject_cast<QLabel*>(form_layout->labelForField(swatches));
        label != nullptr && rows.source != nullptr) {
      label->setText(QObject::tr("Preview:"));
    }
    swatches->set_reserved_colors(own_colors > 0 ? own_colors : palette_room());
  }
  // Unticked (one flattened image) unless the remembered saveOptions/gifSaveMode says animation
  // (GitHub issues 854 and 863); the Animation group shows only while it is ticked.
  QCheckBox* animation_check = nullptr;
  if (form == GifOptionsForm::Choice) {
    animation_check = add_animation_check_row(form_layout, dialog, QStringLiteral("gif"),
                                              QStringLiteral("saveOptions/gifSaveMode"), has_visible_frames);
  }
  content->addLayout(form_layout);

  std::optional<AnimationTimingControls> timing;
  if (form != GifOptionsForm::Still) {
    timing = create_animation_timing_controls(&dialog, AnimationTimingKind::Gif, QStringLiteral("gif"),
                                              std::clamp(options.gif_frame_delay_cs, 0, 0xffff) * 10, 0,
                                              options.animation_keep_earlier_frames,
                                              /*explanation_label*/ false);
    auto* group = add_animation_group(content, dialog, *timing, QStringLiteral("gif"));
    show_animation_group_while_chosen(dialog, group, animation_check);
  }
  const auto section = finish_options_dialog(content, dialog, for_export, QStringLiteral("gif"), document_size,
                                             nullptr, {size_label});
  const auto read = [&, base = options](bool persist) {
    auto current = base;
    current.gif_animate = form == GifOptionsForm::AnimationOnly ||
                          (animation_check != nullptr && animation_check->isChecked());
    if (timing.has_value()) {
      current.gif_frame_delay_cs =
          static_cast<int>(std::clamp<long long>(std::llround(timing->frame_delay->value() * 100.0), 0, 0xffff));
      current.animation_frame_delay_ms = current.gif_frame_delay_cs * 10;
      current.animation_keep_earlier_frames = timing->keep_earlier_check->isChecked();
    }
    if (own_colors == 0) {
      current.palette_colors = rows.colors->value();
      current.palette_dither = rows.dither->currentData().toString() == QStringLiteral("diffusion");
      current.palette_dither_amount = rows.amount->value();
      current.palette_fixed_colors = rows.source != nullptr ? rows.source->colors() : std::vector<RgbColor>{};
    }
    if (section.has_value()) {
      apply_export_section(current, *section, persist);
    }
    return current;
  };
  // The swatches hold room for the colors the file may use, so a landing result never grows
  // the dialog; a new Colors value refits it when that changes the rows.
  const auto refit_after = [&dialog, swatches](const auto& change) {
    const int before = swatches->height();
    change();
    if (swatches->height() != before) {
      fit_options_dialog_height(dialog);
    }
  };
  if (swatches != nullptr && own_colors == 0) {
    const auto reserve = [refit_after, swatches, palette_room] {
      refit_after([swatches, palette_room] { swatches->set_reserved_colors(palette_room()); });
    };
    QObject::connect(rows.colors, &QSpinBox::valueChanged, swatches, [reserve](int) { reserve(); });
    if (rows.source != nullptr) {
      QObject::connect(rows.source->combo, &QComboBox::currentIndexChanged, swatches, [reserve](int) { reserve(); });
    }
  }
  start_file_size_estimate(dialog, size_label, document, QStringLiteral("gif"), [&] { return read(false); },
                           [refit_after, swatches](const WebExportResult& result) {
                             if (swatches != nullptr) {
                               refit_after([swatches, &result] { swatches->set_colors(result.palette); });
                             }
                           });
  if (!for_export) {
    finish_export_dialog_size(dialog);
  }

  if (exec_dialog(dialog) != QDialog::Accepted) {
    return std::nullopt;
  }
  options = read(/*persist*/ true);
  auto settings = app_settings();
  if (timing.has_value()) {
    settings.setValue(QStringLiteral("saveOptions/gifFrameDelayCs"), options.gif_frame_delay_cs);
    settings.setValue(QStringLiteral("saveOptions/animationFrameDelayMs"), options.animation_frame_delay_ms);
    settings.setValue(QStringLiteral("saveOptions/animationKeepEarlierFrames"), options.animation_keep_earlier_frames);
  }
  if (form == GifOptionsForm::Choice && has_visible_frames) {
    // Only the Save As / Export form remembers the mode, and only when the choice was
    // real: the Export Layers as Animated GIF action is always an animation, and a
    // forced flatten (nothing visible) is not the user's preference.
    settings.setValue(QStringLiteral("saveOptions/gifSaveMode"),
                      options.gif_animate ? QStringLiteral("animation") : QStringLiteral("flatten"));
  }
  if (own_colors == 0) {
    settings.setValue(QStringLiteral("saveOptions/gifPaletteColors"), options.palette_colors);
    settings.setValue(QStringLiteral("saveOptions/gifDither"),
                      options.palette_dither ? QStringLiteral("diffusion") : QStringLiteral("none"));
    settings.setValue(QStringLiteral("saveOptions/gifDitherAmount"), options.palette_dither_amount);
    if (rows.source != nullptr) {
      rows.source->persist();
    }
  }
  return options;
}

}  // namespace

std::optional<ImageSaveOptions> prompt_gif_save_options(QWidget* parent, ImageSaveOptions options,
                                                        bool offer_flatten_choice, bool for_export,
                                                        bool has_visible_frames, QSize document_size,
                                                        const Document* document) {
  return prompt_gif_options(parent, std::move(options),
                            offer_flatten_choice ? GifOptionsForm::Choice : GifOptionsForm::AnimationOnly,
                            for_export, has_visible_frames, document_size, document);
}

}  // namespace patchy::ui
