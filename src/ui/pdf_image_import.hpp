#pragma once

#include "core/document.hpp"

#include <QImage>
#include <QString>

#include <optional>
#include <vector>

// A PDF's embedded images opened as documents of their own (docs/pdf-import.md, "Images"):
// each image XObject at its own pixel size, one plain layer, alpha from its soft mask. This
// goes through Patchy's own PDF parser only, so it builds everywhere, the builds without the
// Qt PDF add-on included.

namespace patchy::pdf {
struct EmbeddedImage;
struct EmbeddedImageInfo;
class PageReader;
}  // namespace patchy::pdf

namespace patchy::ui {

// One image opened as its own untitled document.
struct PdfImportedImage {
  Document document;
  // "<PDF file name without its extension>-<n>", n the image's number in the file's list.
  QString title;
  // What Save As suggests: "jpg" for a JPEG image without transparency, else "png".
  QString save_extension;
};

// "<PDF file name without its extension>-<number>": the document title and the base of the
// suggested file name. `number` is 1-based.
[[nodiscard]] QString pdf_image_title(const QString& pdf_path, int number);

// "jpg" for a JPEG (DCT) image that opens opaque, "png" for everything else: a JPEG file
// cannot keep the transparency a soft mask gives the image.
[[nodiscard]] QString pdf_image_save_extension(bool jpeg, bool has_alpha);

// The read image as pixels: RGBA8888 when it has transparency, an opaque format otherwise.
// A JPEG is decoded here. Null when the bytes do not decode.
[[nodiscard]] QImage qimage_from_pdf_image(const pdf::EmbeddedImage& image);

// The document for one read image; nullopt when its pixels do not decode. With
// `alpha_as_layer_mask`, an image that has transparency opens as an opaque layer holding its
// full colours (a PDF image keeps them under its soft mask) plus a layer mask holding the
// transparency, exactly as a transparent image file does under Preferences' "Open image
// transparency as a layer mask" (promote_flat_alpha_to_layer_mask); an opaque image is the
// same either way and never gets a mask.
[[nodiscard]] std::optional<PdfImportedImage> imported_pdf_image(const pdf::EmbeddedImage& image,
                                                                 const QString& pdf_path, int number,
                                                                 bool alpha_as_layer_mask = false);

// What a script sees of one image in the list.
struct PdfImageSummary {
  int page{0};  // 0-based page that paints it first
  int width{0};
  int height{0};
  bool jpeg{false};
  bool has_mask{false};
};

// Opens `path` with Patchy's own parser and lists its images (PageReader::images). Returns
// nullopt with a translated message in *error when the file cannot be read.
[[nodiscard]] std::optional<std::vector<PdfImageSummary>> list_pdf_images(const QString& path,
                                                                          const QString& password, QString* error);

// Reads the listed images (0-based indices into the list; empty means every image) into
// documents, in the order given. Returns nullopt with a message in *error when the file
// cannot be read, an index is out of range or an image does not decode. `alpha_as_layer_mask`
// as for imported_pdf_image.
[[nodiscard]] std::optional<std::vector<PdfImportedImage>> load_pdf_images(const QString& path,
                                                                           const std::vector<int>& indices,
                                                                           const QString& password, QString* error,
                                                                           bool alpha_as_layer_mask = false);

}  // namespace patchy::ui
