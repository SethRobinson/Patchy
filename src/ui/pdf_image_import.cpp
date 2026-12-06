#include "ui/pdf_image_import.hpp"

#include "formats/pdf_document_io.hpp"
#include "ui/image_document_io.hpp"

#include <QBuffer>
#include <QByteArray>
#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QObject>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <exception>
#include <limits>
#include <memory>

namespace patchy::ui {
namespace {

// The reader's messages are QObject-context source strings (PATCHY_TRANSLATE_NOOP).
QString translated(const char* message) {
  return QCoreApplication::translate("QObject", message);
}

std::unique_ptr<pdf::PageReader> open_reader(const QString& path, const QString& password, QString* error) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) {
    if (error != nullptr) {
      *error = file.errorString();
    }
    return nullptr;
  }
  std::vector<std::uint8_t> bytes(static_cast<std::size_t>(std::max<qint64>(0, file.size())));
  const qint64 read = file.read(reinterpret_cast<char*>(bytes.data()), static_cast<qint64>(bytes.size()));
  bytes.resize(static_cast<std::size_t>(std::max<qint64>(0, read)));
  try {
    return std::make_unique<pdf::PageReader>(std::move(bytes), password.toStdString());
  } catch (const std::exception& exception) {
    if (error != nullptr) {
      *error = translated(exception.what());
    }
    return nullptr;
  }
}

}  // namespace

QString pdf_image_title(const QString& pdf_path, int number) {
  return QFileInfo(pdf_path).completeBaseName() + QLatin1Char('-') + QString::number(number);
}

QString pdf_image_save_extension(bool jpeg, bool has_alpha) {
  return jpeg && !has_alpha ? QStringLiteral("jpg") : QStringLiteral("png");
}

QImage qimage_from_pdf_image(const pdf::EmbeddedImage& image) {
  if (image.width <= 0 || image.height <= 0) {
    return {};
  }
  if (image.jpeg.empty()) {
    const auto expected = static_cast<std::size_t>(image.width) * static_cast<std::size_t>(image.height) * 4U;
    if (image.rgba.size() != expected) {
      return {};
    }
    // RGBX when every pixel is opaque, so the document gets a three-channel layer as any
    // opaque image file does.
    QImage pixels(image.width, image.height, image.has_alpha ? QImage::Format_RGBA8888 : QImage::Format_RGBX8888);
    if (pixels.isNull()) {
      return {};
    }
    const auto row_bytes = static_cast<std::size_t>(image.width) * 4U;
    for (int y = 0; y < image.height; ++y) {
      std::memcpy(pixels.scanLine(y), image.rgba.data() + static_cast<std::size_t>(y) * row_bytes, row_bytes);
    }
    return pixels;
  }

  if (image.jpeg.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
    return {};
  }
  QByteArray raw = QByteArray::fromRawData(reinterpret_cast<const char*>(image.jpeg.data()),
                                           static_cast<qsizetype>(image.jpeg.size()));
  QBuffer buffer(&raw);
  buffer.open(QIODevice::ReadOnly);
  QImageReader reader(&buffer, "jpeg");
  // A PDF places the samples as stored: an EXIF orientation inside the JPEG does not apply.
  reader.setAutoTransform(false);
  QImage decoded = reader.read();
  if (decoded.isNull()) {
    return {};
  }
  if (image.jpeg_alpha.empty()) {
    return decoded.convertToFormat(QImage::Format_RGB888);
  }
  // The soft mask is at the size the PDF declares; a JPEG whose own size differs samples it
  // nearest, as the reader does for a mask of another resolution.
  QImage pixels = decoded.convertToFormat(QImage::Format_RGBA8888);
  for (int y = 0; y < pixels.height(); ++y) {
    const int mask_y = pixels.height() == image.height ? y : y * image.height / pixels.height();
    auto* row = pixels.scanLine(y);
    for (int x = 0; x < pixels.width(); ++x) {
      const int mask_x = pixels.width() == image.width ? x : x * image.width / pixels.width();
      const auto at = static_cast<std::size_t>(mask_y) * static_cast<std::size_t>(image.width) +
                      static_cast<std::size_t>(mask_x);
      if (at < image.jpeg_alpha.size()) {
        row[x * 4 + 3] = image.jpeg_alpha[at];
      }
    }
  }
  return pixels;
}

std::optional<PdfImportedImage> imported_pdf_image(const pdf::EmbeddedImage& image, const QString& pdf_path,
                                                   int number, bool alpha_as_layer_mask) {
  const QImage pixels = qimage_from_pdf_image(image);
  if (pixels.isNull()) {
    return std::nullopt;
  }
  PdfImportedImage imported;
  imported.title = pdf_image_title(pdf_path, number);
  imported.save_extension = pdf_image_save_extension(!image.jpeg.empty(), image.has_alpha);
  // The layer is named after the document, as an opened image file's layer is.
  imported.document = document_from_qimage(pixels, imported.title.toStdString());
  // The resolution opening the image as a file of its own would give: a JPEG's recorded
  // density, else the untagged default. The size a page places it at says nothing here.
  if (image.jpeg.empty()) {
    imported.document.print_settings().horizontal_ppi = kUntaggedImportPpi;
    imported.document.print_settings().vertical_ppi = kUntaggedImportPpi;
  } else {
    apply_imported_image_density(imported.document, image.jpeg, pixels);
  }
  if (alpha_as_layer_mask && image.has_alpha) {
    // The colours the PDF stores under the mask stay in the layer (the RGBA copy above keeps
    // them at alpha 0 too); the mask carries the document-alpha marker, so a PNG save writes
    // it back as transparency.
    (void)promote_flat_alpha_to_layer_mask(imported.document);
  }
  return imported;
}

std::optional<std::vector<PdfImageSummary>> list_pdf_images(const QString& path, const QString& password,
                                                            QString* error) {
  const auto reader = open_reader(path, password, error);
  if (reader == nullptr) {
    return std::nullopt;
  }
  std::vector<PdfImageSummary> summaries;
  for (const auto& info : reader->images().images) {
    summaries.push_back({info.page, info.width, info.height, info.jpeg, info.has_mask});
  }
  return summaries;
}

std::optional<std::vector<PdfImportedImage>> load_pdf_images(const QString& path, const std::vector<int>& indices,
                                                             const QString& password, QString* error,
                                                             bool alpha_as_layer_mask) {
  const auto reader = open_reader(path, password, error);
  if (reader == nullptr) {
    return std::nullopt;
  }
  const int count = static_cast<int>(reader->images().images.size());
  std::vector<int> wanted = indices;
  if (wanted.empty()) {
    for (int index = 0; index < count; ++index) {
      wanted.push_back(index);
    }
  }
  std::vector<PdfImportedImage> images;
  for (const int index : wanted) {
    const auto fail = [&](const QString& reason) {
      if (error != nullptr) {
        *error = QObject::tr("Image %1 could not be read (%2).").arg(index + 1).arg(reason);
      }
    };
    if (index < 0 || index >= count) {
      if (error != nullptr) {
        *error = QObject::tr("The PDF has no image %1.").arg(index + 1);
      }
      return std::nullopt;
    }
    try {
      auto imported = imported_pdf_image(reader->read_image(static_cast<std::size_t>(index)), path, index + 1,
                                         alpha_as_layer_mask);
      if (!imported.has_value()) {
        fail(translated("A PDF image used a colour format Patchy could not decode and was skipped."));
        return std::nullopt;
      }
      images.push_back(std::move(*imported));
    } catch (const std::exception& exception) {
      fail(translated(exception.what()));
      return std::nullopt;
    }
  }
  return images;
}

}  // namespace patchy::ui
