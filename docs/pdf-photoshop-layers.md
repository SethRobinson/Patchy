# Photoshop layers in a PDF

Split from [pdf.md](pdf.md). Read before changing how a PDF saved by Photoshop opens. Page import and the Import PDF dialog are in [pdf-import.md](pdf-import.md); the PDF viewer is in [pdf-viewer.md](pdf-viewer.md).

Photoshop's Save As PDF with "Preserve Photoshop Editing Capabilities" keeps the document beside the page. Such a PDF opens as that layered document, the way a [layered TIFF](tiff.md) does (GitHub issue 776). Needs no Qt PDF, so it works in every build.

## Wire format

Pinned on Photoshop 2027 files, byte-compared with PSDs of the same documents (`local-test-fixtures/pdf/photoshop-editable`, with the capture scripts).

- The page dictionary carries `/PieceInfo << /AdobePhotoshop << /LastModified (D:...) /Private N 0 R >> >>` and its own `/LastModified`: the same date in Photoshop 2027's files, 1 to 3 seconds later in CS6 and 2021 files (GitHub issue 776).
- `/ImageResources`: Flate stream of PSD image resource blocks. No 1039 (the profile is the composite's `/ICCBased` stream), no 1060 (XMP is the catalog's `/Metadata`), no channel resources.
- `/StandardImageFileData` with `/StandardImageFileLength` (its decoded size): Flate stream of big-endian tagged blocks padded to 4 bytes, the layout of a layered TIFF's tag 37724 after its header. First `Layr` (8-bit) or `Lr16`, then `LMsk` and the PSD's document blocks (`Patt`, `Txt2`, `lnk2`, `FMsk`, `cinf`...). A document with only a Background has no layer block.
- `/CompositeImage`: the flattened picture (`/Width`, `/Height`, `/BitsPerComponent` 8 or 16, `/ColorSpace` `[/ICCBased ...]` with `/N` 1, 3 or 4, or `[/Lab ...]`), with an `/SMask` when the document has no Background. The layer count stays positive there.
- With the option off there is no `/PieceInfo`. Photoshop refuses PDF for 32-bit documents and above 30000 pixels, so there is no `Lr32` and no PSB form. JPEG compression changes only the visible page image.
- Photoshop's pictures use TIFF predictor 2; at 16 bits that adds whole big-endian samples (`undo_predictor`). The layered read needs it for a 16-bit document's spot channels.
- Some of Photoshop's Flate streams lack their closing checksum (a grayscale save's composite and profile). `inflate_bytes` returns every byte with an "ended early" error, so the reader checks lengths, never that error.

## Saved channels

Alpha and spot channels are in an `Alph` block: u32 channels in the document, u32 saved channels, then one record per channel on a 4-byte boundary: u32 length, u32 channel index, u32 fill (0, or all ones for a channel white outside its stored rectangle), then `8BIM` sub-blocks padded to 4 bytes: `name` (u32 length, UTF-16), `kind` (`8BIM` + `prot`, `sele` or `spot`), `opac` (one byte, 0 to 255), `colr` (the display info's 10 color bytes), `id  ` (u32), `data` (top, left, bottom, right, u16 compression 0 raw or 1 PackBits, rows; absent for a flat channel). The fill is its low byte in every sample byte, at 8 and 16 bits. A spot channel's record never has `data`: its pixels are `/SpotChannels << /N n /XObject << /Im1 ... >> >>` in the private dictionary, one single-component image per spot channel at the document's size and depth, equal to the PSD's spot plane. Unpinned: ZIP compression and a spot image stored as JPEG (the saved channels are then left out with a note).

## Reading

`pdf::has_photoshop_layers` and `pdf::read_photoshop_layers` (formats/pdf_photoshop_layers.cpp, Qt-free on `pdf::File`) hand the blocks to `psd::photoshop_document_from_document_data` (psd/psd_document_data.cpp), the code the layered TIFF reader uses, and parse the result with `psd::DocumentIo::read`.

- The probe is true for a one-page, unencrypted PDF whose layer data starts with a layer block of nonzero count. It searches the bytes for `/AdobePhotoshop` before any parse, so an ordinary PDF costs one scan; a page object moved into an object stream by another program is therefore not found. It decodes 64 bytes of the layer data (`InflateLimits::stop_after`).
- Header from the composite's dictionary (its pixels are never decoded); Indexed, Bitmap and other color spaces are refused. The layer data may pass the Flate cap up to its stated size (`InflateLimits::maximum_bytes`).
- Resources get 1039 from the composite's profile when its own size field fits the decoded bytes, and 1005 from the page size when absent.
- `convert_saved_channels` turns `Alph` (with `spot_planes` from `/SpotChannels`) into resources 1006, 1045, 1053 and 1077 and RLE planes after empty color rows in the image data section, where the PSD reader's layered path reads saved channels. 1053 lists every channel's id, merged transparency's 0 first when the file has it, as Photoshop writes it. A TIFF leaves the conversion off.
- A page `/LastModified` more than 60 seconds after the private data's adds one note ("changed after Photoshop saved it"); the layers open anyway, as in Photoshop, which ignores both the date and a changed page. `page_changed_after_photoshop_save` parses both with `parse_pdf_date` (`D:YYYYMMDDHHmmSS` with an optional `Z` or `+HH'mm'` offset, every part after the year optional, compared in UTC). An equal, earlier or slightly later page date is the same save (`kPhotoshopSaveDateSlackSeconds`); dates that do not parse compare as text, so any difference counts.
- The document is marked `metadata().values["pdf.layers"] = "photoshop"`.

## Writing

"Keep layers for reopening in Patchy or Photoshop" (PDF Options, [pdf.md](pdf.md) "Finishing pass") writes this data: `psd::photoshop_pdf_layers` (psd_tiff.cpp) runs the PSD writer as the layered TIFF does (always RGB) and splits it; `pdf::finish_pdf` (formats/pdf_finish.cpp) adds the objects and the page's `/PieceInfo`.

- The layer data is the layered TIFF's tag 37724 after its header (`document_data_blocks`, shared with `write_layered_tiff`), with the layer count made positive. `/ImageResources` drops 1039, the metadata resources a TIFF keeps in tags (1028, 1058, 1059, 1060, 1061) and the saved-channel resources (1006, 1007, 1045, 1053, 1077): Patchy writes no `Alph` block, so saved channels are left out.
- `/CompositeImage`: the PSD's flattened planes interleaved, Flate without a predictor, 8 or 16 bits, `[/ICCBased]` with the document's embedded profile or `/DeviceRGB` without one, and a `/DeviceGray` `/SMask` of straight alpha (no `/Matte`) when the document has no Background.
- The private dictionary has `/CompositeImage`, `/ImageResources`, `/StandardImageFileData`, `/StandardImageFileLength` (decoded size), `/RoundTrip true` and `/SaveTransparency`; the page and `/AdobePhotoshop` carry the same `/LastModified` (UTC, `pdf_date_now`), so the reader adds no "changed" note.
- Limits are Photoshop's: `photoshop_pdf_layers` refuses 32-bit and a side above `kPhotoshopPdfLayersMaxPixels` (30000), and `finish_pdf` refuses a file of more than one page. The page itself is whatever the PDF writer drew (flat, editable objects, a downsampled image), unchanged.
- An encrypted file keeps the data inside the encryption; the probe sees it only after the password (it reads unencrypted files only), so such a PDF opens through the PDF path, not as layers.

Tests: `pdf_finish_keeps_layers_for_reopening`, `pdf_finish_keeps_sixteen_bit_and_transparent_layers`, `pdf_finish_refuses_layers_beyond_photoshop_limits`, `ui_pdf_export_keeps_layers_and_password_to_a_unicode_path`.

## App open path

`pdf_path_has_photoshop_layers` (main_window_files.cpp, memory-mapped, last answer cached) decides three places: `open_document_path` skips the viewer, `load_document_interactive_once` skips the Import PDF dialog, and `load_document_from_path` tries `open_layered_pdf` before the page import (so scripts and command-line opens get the layers too). The viewer's Edit... still imports pages (`PdfImportDialogStart::import_pages`). File Info comes from the PDF (`capture_file_info`). Layers that cannot be read: the page is imported at the remembered resolution and the notes say why. Save routes to Save As with `.psd`, as for every PDF ([pdf.md](pdf.md)); Patchy's own PDF saves write this data only with "Keep layers for reopening" (Writing, above).

Tests: `pdf_photoshop_layers_*` (synthetic files from tests/photoshop_pdf_fixture.hpp, damaged data, a Unicode path, the date parser and the gap's edges, Photoshop's files against their PSDs, and the reporter's CS6 and 2021 files `issue-776-*.pdf` in the same local fixture folder), `ui_photoshop_pdf_*`.

