# RGB color profiles

Patchy edits, composites and shows every RGB document as sRGB: the canvas, the tools, the
color picker and every filter treat RGB values as sRGB values. A file whose pixels are in
another RGB profile (Display P3 from phones, Adobe RGB and ProPhoto from cameras and
editors) therefore looks dull or shifted unless its pixels are converted. Patchy converts
such files on open and has Edit > Convert to Color Profile. Real working spaces and a
profile list in New Document are a later step; CMYK is [cmyk.md](cmyk.md).

Code: `src/color/rgb_profiles.{hpp,cpp}` (Qt-free, vendored Little CMS), the open hook
`convert_opened_rgb_profile` in `src/ui/main_window_files.cpp`, the dialog in
`src/ui/convert_profile_dialog.cpp`, the command in `src/ui/main_window_palette.cpp`.

## Converting on open

- After the reader and `capture_file_info` ran, a document whose
  `DocumentColorState::embedded_icc_profile` is a usable RGB profile that is not sRGB
  (`opened_rgb_profile_converts`) converts to sRGB unless the preference below says Keep or
  Ask, the same way for every format whose reader keeps the tag (tested: PSD,
  PSB, layered and flat TIFF, PNG, JPEG, WebP, JPEG XL, AVIF, 8 and 16 bits; GIF, BMP and
  JPEG 2000 take the same path). Readers that already convert to sRGB
  themselves (WIC HEIF and JPEG XR, LibRaw, the HEIF Qt fallback) never leave a tag, so
  nothing happens twice. CMYK sources (they open in CMYK Proof), non-RGB PSD modes and
  documents already in palette mode are skipped.
- Intent: relative colorimetric with black point compensation, Photoshop's conversion
  defaults (Color Settings and Convert to Profile). For the matrix profiles nearly every
  file carries, perceptual and relative colorimetric are the same mapping anyway.
- Afterwards the document has no embedded profile (plain sRGB). File Info keeps the file's
  profile in `source_icc` with the "converted ... reference only" note, and the PNG
  `sRGB`/`gAMA`/`cHRM`/`cICP` color chunks are dropped (they described the source space).
  An RGB PSD save writes resource 1039 only from the embedded profile, so the converted
  file carries no stale tag (`image_resources_for_document`); this also makes File Info's
  "drop the profile" stick for PSDs.
- Import Notes: "Converted from the color profile <name> to sRGB", plus a second note when
  the document holds text, shape, fill or adjustment layers or layer effects (below;
  `document_keeps_stored_colors`). Both are left out after the question below, which says
  them itself. A profile Little CMS cannot use keeps the pixels and tag, with a note saying
  so.
- Preference: Application tab, "Opening files in another RGB profile"
  (`preferencesRgbProfileOpenCombo`, `RgbProfileOpenChoice` in `app_settings.hpp`): Convert
  to sRGB (default), Keep the file's profile, Ask every time. Two permanent keys hold it:
  `imports/convertRgbProfilesToSrgb` (default true) is Convert or Keep, exactly as when it
  was a check box, and `imports/askRgbProfileOnOpen` (default false) adds Ask. Storing Ask
  also stores Convert. Keep leaves the file's values with its tag, which saves write back.
  OK writes the keys only when the row changed.
- Ask (GitHub issue 779): the worker load leaves the document alone
  (`defer_rgb_profile`, `OpenDocumentResult::rgb_profile_pending`) and
  `load_document_interactive` then shows `rgbProfileOpenDialog` (`ask_rgb_profile_on_open`
  in `convert_profile_dialog.cpp`): the file and its profile, each in quotes, an explanation
  that names the two buttons by their own labels, a sentence that stored colors keep the
  file's values when the document has such layers or effects (`rgbProfileOpenStoredColorsNote`),
  Convert to sRGB or Keep Profile, a
  rendering intent and black point compensation for that one conversion (the defaults above
  every time, never stored), and "Don't ask again", which stores the answer as the choice.
  Cancel cancels the open. Convert runs off the UI thread behind the open's progress dialog.
  The row reads Convert to sRGB, Keep Profile, Cancel on every platform: both answers are
  `ActionRole` buttons added in that order, because a button box sorts roles in each
  platform's own order and keeps the adding order only within one role (KDE put an action
  button before the accept button). Convert is the default button, so Enter converts.
  One question per file: every page of a multi-page TIFF gets the same answer, and a folder
  or multi-file open asks for each file that needs it until "Don't ask again". Only an open a
  person can answer asks (Open, Open Folder, drops, Reopen); a running script, an unattended
  run, Files as Layers, Place and the scanner follow the Convert or Keep key, so Ask
  converts there.

## What converts

`convert_document_rgb_profile` converts image content and leaves coverage alone:

- Converted: pixel layers (not text, shape or fill layers), Smart Object preview rasters, the
  imported indexed palette (pixels and entries go through the same transform, so they still
  match), the retained flat PSD composite.
- Untouched: layer masks, saved channels, alpha.
- Not converted (stored colors keep their file values): text colors, shape and fill layer
  colors and gradients, adjustment layer parameters, layer style colors, artboard colors.
  Their rasters are left as they are too, so a later re-render does not shift them. A Smart
  Object re-rendered from its embedded file shows that file's own values (it is not
  converted to the parent's profile). Converting these is step 2 work.
- A text layer is a pixel layer that carries its text as metadata (`layer_is_text`), never a
  `LayerKind::Text` layer, so a test on the kind alone misses it.
- Export for Web passes `TextRasters::Convert`: its copies are only flattened, so their text
  never re-renders. An animated export converts a copy that still has its layers, and with
  the default (`Keep`) its text frames would keep the source profile's values. Shape and fill
  rasters in that layered copy are not converted.

## sRGB detection

`is_srgb_profile` compares meaning, not bytes, so every sRGB variant (HP's v2 table
curves, Qt's and Little CMS's parametric ones, v4) is left alone: a matrix profile is sRGB
when its three colorants match sRGB's within 0.003 and either its description names sRGB
(and not "linear") or its tone curves follow the sRGB curve within 0.004 at 33 points. A
table-based profile is sRGB only by a description naming sRGB.

## Bit depths

- 8 and 16-bit: Little CMS transforms `TYPE_RGB(A)_8/16` with `cmsFLAGS_COPY_ALPHA`, built
  without the pixel cache (thread-safe), rows converted through a scratch row.
- 32-bit documents hold linear light (Photoshop's model: linear values in the profile's
  primaries), so they convert through the colorant matrices, destination inverse times
  source, without clipping: out-of-gamut colors go negative or above 1. Both profiles must
  be matrix profiles; a table-based one refuses the conversion (open keeps the tag with a
  note, Convert to Color Profile reports it).

## Edit > Convert to Color Profile

`edit.convert_to_profile` (no default key), dialog `convertToProfileDialog`: the current
profile (the embedded description, `kSrgbProfileName` when untagged), a destination list
(sRGB first, then `installed_rgb_profiles()`: RGB display, input, output and color space
profiles from the operating system's and Adobe's folders, the same scan as the CMYK list;
then Choose Profile File...), rendering intent and black point compensation. One undo step;
the converted profile becomes the embedded one, none for sRGB, matching the open path.
Refused in CMYK Proof and palette (Indexed) mode with a status message. The choices persist
under `color/convertProfileDestination`, `color/convertProfileIntent` (the
`rendering_intent_token` values) and `color/convertProfileBlackPoint`. A document in a
non-sRGB profile still displays as sRGB values, which the dialog says. Below the list,
`convertToProfileSourcesNote` (desktop only) says sRGB is built in and the rest are the
profiles installed on this computer, or that none are, and points at the Choose Profile File... entry.
Patchy ships no RGB profile files: sRGB is Little CMS's generated profile, and a profile
the user picks is read in place, never copied into Patchy (only embedded in the converted
document, as every color-managed editor does). The command id and settings keys keep the
menu's first name, "Convert to Profile".

Scripting: `doc.colorProfile` and `doc.convertToProfile(profile, {intent,
blackPointCompensation})` ([scripting-api-changes.md](scripting-api-changes.md)); `app.open`
follows the preference and never asks (Ask converts).

## Tests

Core `rgb_profile_*` (sRGB variants, P3 and Adobe RGB against the published matrices at 8,
16 and 32 bits, document conversion, text rasters kept or converted, Unicode profile paths,
PSD saves without the stale tag); UI `ui_open_converts_rgb_profiles_to_srgb` (every writer that embeds a profile, read
back with Keep and Convert), `ui_open_asks_about_rgb_profiles` (the question: Keep, Convert,
Cancel, "Don't ask again", scripts never asked), `ui_preferences_rgb_profile_open_choice`
(the row and the mapping of the old key), `ui_rgb_profile_question_says_stored_colors_stay`,
`ui_rgb_profile_question_buttons_follow_the_sentence_order` (every `button-layout` value),
`ui_rgb_profile_open_choice_captures`,
`ui_convert_to_profile_dialog_converts_and_undoes`, `ui_script_convert_to_profile`,
`ui_web_export_animation_converts_text_frames_to_srgb`. Test
profiles come from `create_rgb_matrix_profile`; Patchy ships no RGB profile data.
