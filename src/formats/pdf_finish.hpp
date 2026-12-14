#pragma once

#include "psd/psd_tiff.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <vector>

// The last pass over a PDF Patchy finished writing (docs/pdf.md, "Finishing pass"), for the
// two options that change the whole file whichever writer made its pages: the image writer
// (formats/pdf_image_writer) or Qt's engine (ui/pdf_export_editable.cpp).
//
// - Layers for reopening: the page gets Photoshop's /PieceInfo /AdobePhotoshop dictionary
//   with the layered document beside it (psd::photoshop_pdf_layers), the form
//   formats/pdf_photoshop_layers.hpp reads and Photoshop opens with its layers
//   (docs/pdf-photoshop-layers.md, "Writing").
// - An open password: every string and stream is encrypted with AES-256 under the standard
//   security handler, revision 6 (make_aes256_security in formats/pdf_crypt.hpp).
//
// The file is parsed and written again whole: every object at its number, the streams'
// stored bytes unchanged (encrypted when there is a password), one classic cross-reference
// table. Qt-free.
namespace patchy::pdf {

struct FinishOptions {
  // Attached to the file's only page when set.
  const psd::PhotoshopPdfLayers* photoshop_layers{nullptr};
  // The /LastModified both the page and the private data carry ("D:YYYYMMDDHHmmSSZ");
  // empty takes pdf_date_now().
  std::string modified_date;
  // UTF-8. Empty writes no encryption.
  std::string open_password;
  // Tests only: the bytes the encryption would draw from the system's secure random source
  // (kAes256SecurityRandomBytes, then 16 for the file identifier). Empty draws them.
  std::vector<std::uint8_t> random_bytes;
};

[[nodiscard]] bool finish_needed(const FinishOptions& options) noexcept;

// The finished file. Throws std::runtime_error (a translatable message) when the input is not
// a PDF Patchy can rewrite (damaged, already encrypted), when layers are asked for and the file
// has more than one page, or when the result would outgrow the ten-digit offsets.
[[nodiscard]] std::vector<std::uint8_t> finish_pdf(std::span<const std::uint8_t> bytes, const FinishOptions& options);

// The current time as a PDF date in UTC.
[[nodiscard]] std::string pdf_date_now();
// `count` bytes from the system's secure random source (std::random_device, which draws from
// the operating system's generator on every platform Patchy builds for).
[[nodiscard]] std::vector<std::uint8_t> secure_random_bytes(std::size_t count);

}  // namespace patchy::pdf
