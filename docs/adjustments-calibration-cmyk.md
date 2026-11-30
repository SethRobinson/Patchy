# Adjustment calibration: CMYK and Grayscale documents

Split from [adjustments-calibration.md](adjustments-calibration.md), whose conventions apply: adjustment layers of CMYK and Grayscale documents, which Photoshop evaluates on the ink channels or the gray channel, and what an RGB save keeps of them.

## Adjustment layers of CMYK documents

Patchy converts a CMYK file's pixels to RGB when it reads it, but an adjustment layer is
not pixels: Photoshop evaluates it on the ink channels. The same Levels numbers run on RGB
matched Photoshop on 28 percent of the pixels of psd-tools' `levels_cmyk.psd`; run on the
inks they match on 99.9 percent (worst channel miss 7/255 at the 16 pinned probes).

- `InkSpace` (`core/ink_space.hpp`) is the document's CMYK profile sampled both ways:
  sRGB to inks on a 33-node grid, inks to sRGB on a 17-node grid, 16-bit samples,
  integer trilinear and quadrilinear interpolation (deterministic across toolchains).
  `build_cmyk_ink_space` (color module, lcms2, relative colorimetric with black point
  compensation, like the pixel conversion) builds it; the PSD reader registers it under
  an id hashed from the profile bytes and stamps it on every adjustment layer it reads
  (`kLayerMetadataAdjustmentInkSpace`).
- `adjustment_runs_in_ink_space`: Levels, Curves, Invert, Posterize, Brightness/Contrast
  and (CMYK only) Exposure. `apply_adjustment_to_color` then takes the color to the inks, maps each
  ink through a 256-entry table built from the ordinary per-channel math, and returns to
  sRGB. Cyan, magenta and yellow read the records an RGB document calls red, green and
  blue; the black ink has its own (`LevelsAdjustment::black_ink`, the `levl` block's
  fifth record, and `CurvesAdjustment::black_ink`, curve index 4). Ink values are the stored ones (0 = full ink), the domain Photoshop's CMYK
  Levels reads. `build_adjustment_lut` returns nullopt for these, so every compositor
  takes the per-pixel path.
- Supported 8-bit CMYK stacks evaluate Threshold directly on retained ink planes
  in `render/native_cmyk.cpp`: round `(30*C + 59*M + 11*Y)/100`, multiply by
  inverted K and round to a byte, then compare with the level. Output has no CMY
  ink and either full or zero K. The final profile conversion gives K-only black
  its correct display tone. Five levels over 4096 synthetic native colors match
  Photoshop exactly (`cmyk-render/threshold*`); masks, opacity and group coverage
  blend the adjustment in ink space. Imported CMYK Channel Mixer also works on the
  retained plates, including supported 16-bit adjustment stacks, and uses profile
  separation when that stack cannot supply the original plates. See
  [Channel Mixer](adjustment-kinds.md#channel-mixer) for its native TIFF calibration.
  Hue/Saturation and Color Balance use RGB math.
- Grayscale documents get the one-channel form (`InkSpace::is_gray`, `build_gray_ink_space`):
  the 256 stored gray values through the gray profile and the nearest-value inverse.
  Their Levels record and curve sit in the slot RGB calls red (index 1; the composite
  stays at the identity), so the reader copies it to green and blue; on red alone it
  tinted the picture. Threshold is channel-wise here too. Photoshop's flatten of
  psd-tools' `levels_grayscale.psd` and `curves_grayscale.psd` is matched within 3/255 and
  1/255 (22/255 without the gray space, a visible tint before the copy). Pinned by
  `psd_tools_grayscale_adjustments_apply_to_the_gray_channel_if_available`.
- An untagged 8/16-bit Grayscale file gets the gray space of the assumed Dot Gain 20% profile ([file-formats-psd.md](file-formats-psd.md)), as Photoshop evaluates it in its working gray; `exposure_grayscale.psd` stripped of its profile renders within 2/255 of the tagged file (`psd_tools_untagged_grayscale_reads_like_dot_gain_20_if_available`).
- No profile on CMYK without an installed default, or one lcms2 cannot use: no ink space, RGB math as before.
- On RGB saves the black ink's record is never written: Photoshop 2026 silently turns a Levels layer
  of an RGB document into a plain empty layer, mask gone, when the `levl` block's fifth
  record is not the identity.
  A `curv` payload that carries a fifth curve is regenerated without it for the same
  reason instead of being passed through.
- Eligible unchanged 16-bit CMYK/grayscale documents retain their source channels,
  profile and adjustment blocks on layered saves: [preservation rules](psd-native-color.md).
- Gap on RGB saves: the layer is written as an ordinary RGB adjustment, so
  Photoshop, and Patchy after a reopen in another run (the id is then unregistered),
  evaluate it on RGB again. Pinned by `psd_tools_cmyk_levels_run_on_the_inks_if_available`.
