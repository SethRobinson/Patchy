#pragma once

#include "core/document.hpp"
#include "psd/psd_document_io.hpp"

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

// Photoshop layers in a PDF (docs/pdf-photoshop-layers.md). Photoshop's Save As PDF with
// "Preserve Photoshop Editing Capabilities" keeps the document in the page's /PieceInfo
// /AdobePhotoshop /Private dictionary: the PSD image resources (/ImageResources), the layers
// as the tagged blocks a layered TIFF carries (/StandardImageFileData: 'Layr' or 'Lr16',
// 'LMsk', the document blocks, 'Alph' for saved channels), the flattened picture
// (/CompositeImage) and the spot channels' pictures (/SpotChannels). Reading rebuilds those
// into a PSD stream (psd_document_data.hpp) and parses it with the PSD reader, so such a PDF
// opens as the layered document it was saved from. Qt-free: it needs no PDF renderer.
namespace patchy::pdf {

// True for a one-page PDF whose page carries that dictionary with layer data whose first
// block is a layer block with a layer count other than 0. False for everything else: a PDF
// with no private data, a flat document saved with the option on (it has no layer block), a
// file of several pages, one that needs a password, or anything that is not a PDF. The page
// object must be readable as plain text in the file (the bytes are searched for
// "/AdobePhotoshop" first, so an ordinary PDF costs one scan and no parse); Photoshop writes
// it that way.
[[nodiscard]] bool has_photoshop_layers(std::span<const std::uint8_t> bytes) noexcept;

// Opens the layers. Throws std::runtime_error naming the problem when the private data is
// missing, damaged or in a layout Patchy does not read; the caller then imports the page the
// way it always has. Notices go to options.notices: what the PSD reader says, saved channels
// left out, and a page changed after Photoshop saved it (the page's /LastModified differs
// from the private data's).
[[nodiscard]] Document read_photoshop_layers(std::span<const std::uint8_t> bytes, psd::ReadOptions options = {});

[[nodiscard]] Document read_photoshop_layers_file(const std::filesystem::path& path, psd::ReadOptions options = {});

// The PSD stream read_photoshop_layers parses, for tests and diagnostics.
[[nodiscard]] std::vector<std::uint8_t> photoshop_document_from_pdf(std::span<const std::uint8_t> bytes,
                                                                    std::vector<std::string>* notices = nullptr);

}  // namespace patchy::pdf
