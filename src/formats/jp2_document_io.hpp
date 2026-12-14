#pragma once

#include "formats/format_registry.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace patchy::jp2 {

// JPEG 2000 (.jp2 wrapped, .j2k/.j2c/.jpc raw codestreams, .jpx/.jpf): ISO/IEC 15444-1
// Part 1 through the vendored OpenJPEG 2.5.3 (src/formats/openjpeg, BSD-2-Clause;
// docs/hdr-formats.md and the licensing record in docs/legal-licensing.md). Reads the
// first image: gray, gray+alpha, RGB(A), sYCC (converted to RGB, chroma upsampled) and
// CMYK (naive ink mix) at 1 to 16 bits per component, 8-bit components opening as an 8-bit
// document and deeper ones as 16-bit. Writes the flattened document as a JP2 at the
// document's integer depth, RGB(A): lossless (5/3 reversible) unless WriteOptions ask for 9/7.

[[nodiscard]] const std::vector<std::string>& jp2_extensions();
[[nodiscard]] bool is_jp2_extension(std::string_view extension);
[[nodiscard]] bool sniff(std::span<const std::uint8_t> bytes) noexcept;

// Throws std::runtime_error with a PATCHY_TRANSLATE_NOOP message on a damaged or
// unsupported file; OpenJPEG's own English reason, when it gave one, follows a colon.
[[nodiscard]] FormatReadResult read_jp2(std::span<const std::uint8_t> bytes);

// Save As's JPEG 2000 Options (GitHub issue 845; ImageSaveOptions::jp2_lossless and
// jp2_quality): lossless by default, the bytes every save wrote before the option existed.
// Lossy codes the same image (depth, alpha) 9/7 irreversible at jp2_quality_psnr_db(quality).
struct WriteOptions {
  bool lossless{true};
  int quality{80};  // 1..100, lossy only
};
[[nodiscard]] std::vector<std::uint8_t> write_jp2(const Document& document, const WriteOptions& options = {});
// The Quality percent's PSNR target in dB: 20 + 0.3 x quality (1 gives 20.3, 50 gives 35, 80
// gives 44, 100 gives 50). Out-of-range values clamp to 1..100.
[[nodiscard]] double jp2_quality_psnr_db(int quality);

// Interleaved 8-bit samples for the stream encoders below: 1 component (gray), 3 (RGB, coded
// through the irreversible colour transform) or 4 (CMYK inks, coded as they are).
struct SampleImage {
  std::span<const std::uint8_t> samples;
  int width{0};
  int height{0};
  int components{0};
};

// JP2 streams for PDF image XObjects (/JPXDecode, docs/pdf.md "Image compression"). Part 1
// only: one quality layer, up to six resolutions, 64x64 code blocks, no tiles. OpenJPEG runs
// single-threaded here, so the same samples give the same bytes on every run of a build.
// Each throws std::runtime_error on bad input or an encoder failure.
//
// Lossy 9/7 (irreversible) aimed at `target_psnr_db`, OpenJPEG's distortion target (measured
// after the colour transform, so the PSNR of the decoded RGB lands a few tenths lower).
[[nodiscard]] std::vector<std::uint8_t> encode_jp2_at_psnr(const SampleImage& image, double target_psnr_db);
// Lossy 9/7 in at most `max_bytes`: the rate control aims lower on each of up to six tries
// until the stream fits (a budget too small for any stream returns the last try).
[[nodiscard]] std::vector<std::uint8_t> encode_jp2_at_size(const SampleImage& image, std::size_t max_bytes);
// PSNR in dB of two equally long 8-bit sample runs; infinity when they are equal.
[[nodiscard]] double sample_psnr_db(std::span<const std::uint8_t> a, std::span<const std::uint8_t> b);
// How a PDF page's JPEG 2000 is sized: at least the fidelity of `reference` (the same samples
// coded as JPEG at the chosen quality, then decoded) and never larger than that JPEG's
// `reference_bytes`. The stream aims a little above the reference's PSNR and is decoded to
// check it got there (aimed higher up to twice more when not); when the stream that reaches
// it would be larger than the JPEG, it is coded again at the JPEG's size instead.
[[nodiscard]] std::vector<std::uint8_t> encode_jp2_like_reference(const SampleImage& image,
                                                                  std::span<const std::uint8_t> reference,
                                                                  std::size_t reference_bytes);

}  // namespace patchy::jp2
