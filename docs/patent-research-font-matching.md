# Font matching claim comparison (December 2026)

Engineering claim comparison for Find Matching Font ([font-matching.md](font-matching.md), GitHub issue 844): the user selects one line of raster text, types what it says, and Patchy ranks installed fonts by how closely their rendering of that string matches the selected pixels. Binding boundary: "Font matching" in [legal-constraints-scanning.md](legal-constraints-scanning.md#font-matching). Claims were read from the granted text (or the published application where noted) at the USPTO Patent Public Search service on 2026-12-14 ([method](patent-research.md#reading-patent-text)). End dates are estimates: earliest non-provisional US filing plus 20 years plus term adjustment, before any terminal disclaimer or lapse. Not read: prosecution histories, non-US family members. A keyword sweep of US documents cannot show that nothing else exists. A second reading on 2026-12-18, the same way, covered result rows that draw part of the line and Pick One Line.

## Related documents

- [patent-research-font-replacement.md](patent-research-font-replacement.md): suggestions for missing fonts, font downloads, and the Google Fonts index search.

## Patchy's design as compared

- **Reference.** Only the pixels the user selected, on the active layer or the composite, or a box of them that the user drags around one line in the dialog (Pick One Line, 2026-12-18). Nothing finds that line: the rows Read Text reads are counted to tell the user that there are several, and their boxes are not used. The ink is each pixel's color distance from the background color estimated on the selection's border, scaled by a high percentile of that distance. No text layer, text frame or known font is ever the reference.
- **Text.** The characters the user typed. A button may fill the field by text recognition with the user's chosen engine ([ocr.md](ocr.md)); nothing recognizes unasked.
- **Candidates.** Installed, bundled and user-added fonts with their style faces; a face lacking a glyph for a typed character is skipped internally.
- **Fit.** Each candidate renders the whole string at a fixed reference size, is cropped to its ink box and resampled onto the same grid as the selection's ink box (one whole-line box fit, horizontal and vertical factors; the expired Xerox US 6741745 fitted a scale factor per word). The difference between the two ink boxes' width-to-height ratios is a penalty term. Point size comes from the fitted vertical scale.
- **Score.** Both grids get one fixed Gaussian blur; the score is one minus their normalized correlation, plus the ratio penalty. A few fixed letter-spacing values are tried per face and the best kept. Fonts are ranked by score; the list previews each in the user's text, a long line by its first words only (the score is of the whole line).
- **Text layer.** Create Text Layer (2026-12-18) makes one opaque point text layer over the unchanged image in the picked face, at the fitted size and in the line's sampled color, holding only text the user typed. After Read Text it starts an empty layer for the user to type in ([binding entry](legal-constraints-scanning.md#font-matching)).
- **Never.** A trained model, learned embedding, neural network or learned feature vector of any kind; automatic text detection; per-glyph segmentation; keypoint, curvature or Gabor features; an online service.

## Learned font identification

Every independent claim of these needs a trained model, a neural network or an embedding; the design has none.

| Patent | Est. end | Independent claims require |
|---|---|---|
| Monotype US 11657602 | 2038-10-30 | Identifying a font in an image with a machine learning system trained partly on synthetic text over captured backgrounds and partly on capture-distorted images |
| EEUM US 12333836 | about 2043-09 | A CNN (convolution, pooling, fully connected) giving a probability per font, trained on synthetic text patches |
| Adobe US 9501724 (DeepFont) | 2035-06-09 | A CNN trained on cropped patches of synthesized text with variances |
| Adobe US 12731422 | about 2044-08 | A font recognition ML model trained on text from a multi-attribute probabilistic model |
| Adobe US 10528649 (read in full) | 2036-09-29 | A font-recognition neural network's classification scores plus feature distances to local fonts, combined as a weighted sum |
| Adobe US 10783408 | 2037-08-25 | A CNN's probability distribution over trained fonts for a user-selected image area, plus a similarity scalar for untrained fonts |
| Adobe US 12801830 | 2045-06-02 | A classifier network's image and font embeddings; claim 16 re-ranks by embeddings of the image text rendered in suggested fonts |
| Adobe US 12210813 | 2042-11-21 | A multi-modal font model with outline, point and metric encoders in a latent space |
| Adobe US 11625932 | 2041-02-26 | A visual-feature classification model building a font map, then a higher-resolution map of a target area |
| Adobe US 10803231 | 2039-03-29 | A tag-based font retrieval neural network |
| Monotype US 11537262, US 12650755 | 2036-07-20 | Font attributes with interest levels fed to a trained learning machine |
| Adobe US 9824304, 9875429, 10699166, 10984295, 10074042, 10467508, 10515295, 10515296, 10592787, 10878298, 11244207, 11636147, 11216658, 11763583, 11126788, 10007868, 10380462, 10783409 | 2035 to 2039 | Learned similarity, glyph networks, character mask networks or learned font descriptors |

MixFont's Lens model is also licensed for non-commercial use only ([legal-licensing.md](legal-licensing.md) has no entry for it; it is not used).

## Non-learned comparisons

| Patent | Est. end | Independent claims require | Patchy's design |
|---|---|---|---|
| Adobe US 12608966 (pub. US 2025/0087006) | 2044-08-26 | Document layout data with a text frame holding a string in a first font; a first image of the frame rendered in that font; second images of the string rendered within the frame's bounds in candidate fonts; ranking by pixel-wise alignment; a listing in that order (claims 1, 11, 17; 17 adds an overset evaluation) | The reference is raster pixels the user selected, never document layout data or a rendering of a known first font; candidates are fitted to the selection's ink box, not a text frame's bounds; no overset evaluation. The render, score, rank and list steps are otherwise alike |
| Petal Cloud US 12001777 | 2041-03-31 | A target dot matrix generated from the font the operating system currently uses, pixel-matched against fonts the OS loaded; another application's font switched to the match | The reference is not rendered from a known font; no other application's font is changed |
| Adobe US 11036915, claim 12 | 2036-03-10 | The user asks for fonts similar to a selected font; a static pre-computed list made off the device plus a dynamic list made on it; font feature vectors compared to a threshold | The query is pixels, not a selected font; no pre-computed or supplemental lists; no feature vectors |
| Adobe US 7720318 (claims 1, 18, 29 read again 2026-12-18) | 2028-08-20 | Fingerprints of relative line widths, from width differences at the line endings of a multi-line document in a proportional font, compared with the same for test text rendered in a test font. Dependents 3, 4, 20, 21: the test text set in lines that match the lines of the first text; 14: the test text typed or from OCR | One line is compared as pixels; nothing compares the widths of two or more lines, and no test text is set on several lines |
| Adobe US 10074042; US 10467508 | 2036-06-04; 2035-10-06 | A box for the text predicted "automatically and without user intervention" by a model trained on font images (US 10074042: a margin loss over anchor, positive and negative images; US 10467508: cropped portions processed independently, and the average or median of the box's top and bottom lines), usable to mark the region whose font is to be recognized | The region is the user's: the selection, or a box the user drags around one line in the dialog. No model predicts it and no detector box is the reference |
| Celartem US 8488886 | 2031-10-05 | One glyph reduced (claim 2: to 1 bit) and normalized, XOR'ed with prototypes over the lesser row count, the "on" pixels of unmatched rows added | No glyph segmentation, no 1-bit XOR; both images are resampled onto identical grids, so there are no unmatched rows |
| Google US 8755595 | 2031-12-05 | A transcription rendered in fonts and orientations into word templates with per-character boxes; per-character box refinement; the character templates output as OCR training data | The match stops at the whole line: no per-character boxes, no templates, no training data |
| Adobe US 10127199 | 2034-05-27 | A letterform model with keypoints and detail-shape areas; visual descriptors compared between fonts | No keypoints, letterform model or descriptors |
| KFUPM US 9014481 | 2034-04-22 | Curvature or Log-Gabor features and a fixed Euclidean distance to predefined fonts | No feature vectors |
| Amazon US 9349202 | 2033-02-07 | Every independent claim ends in a reflowable content file with a dominant font per paragraph | No file output; the result sets the Type tool's font |
| K-NFB US 8588528 | 2031-02-20 | OCR text formatted in the detected style and overlaid on the scanned words at 25 to 75 percent transparency, differences marked | Previews stay in the dialog's list; nothing is overlaid on the canvas |
| Xerox US 8768061; Intuit US 10354161 | 2033-01-18; 2037-09-19 | Font size from histograms of OCR character box heights; size from contour area over rectangle width | Size comes from the whole-line fit |
| Adobe US 9465776 | 2034-10-23 | A font list filtered to fonts holding glyphs the user selected in digital content, then applied | The characters are typed; the glyph check only skips faces internally |
| IBM US 9002877, US 9218325; Adobe US 9741142; Konica Minolta US 8416243 | 2031 to 2035 | An attribute-matrix query with no image; a font synthesized from scanned characters; a resident font scaled for printing | Not on point |

## Earlier work

- Xerox US 6741745 (filed 2000-12-18, term ended 2020): for each candidate typeface and each OCR'd word of a scan, a scale factor that fits the typeface's rendering of the word to the word's size (claim 5: its bounding box); clusters of scale factors pick typeface and size. Public basis for fitting a rendering of known text to the image's ink box and taking point size from the fit.
- Xerox US 5253307 and US 5513277 (filed 1991): typeface, point size and stroke width from distance distributions. Zramdini and Ingold, Electronic Publishing 6(3), 1993, and IEEE PAMI 20(8), 1998: weight, slope and size from projection profiles. WhatTheFont (2000): an online font identifier.

## Facts that would change the comparison

- Any font-to-font similarity built on this engine (a "find similar fonts" for a font, missing-font replacement ranked by rendering) meets US 12608966, US 12001777 and US 11036915 element by element more closely: it needs its own comparison first.
- A box for the line that a detector, a recognizer or any automatic split of the selection produced, instead of one the user dragged.
- A reference rendered from a known font, or read from a text layer's text, font, frame or bounds.
- An entry point from missing-font handling, a text layer's menu, or a "similar to this font" command.
- Fitting to a text frame's bounds, or an overset check.
- Per-glyph segmentation or per-character box refinement after the line match; 1-bit XOR with leftover-row counts.
- More than one line, scored or prefiltered by relative line widths.
- Size taken from OCR box histograms or contour areas.
- An OCR-filled candidate overlaid semi-transparently on the canvas with mismatches marked.
- Renderings or templates exported as training data.
- Any trained model, learned embedding or learned feature vector, automatic text detection, or an online service.
