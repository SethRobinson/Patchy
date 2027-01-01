# Tool options that survive a restart

Read this before adding an options-bar control or a tool. The next launch selects the tool that was active at quit and every options bar shows the values it had, the way Photoshop keeps tool options (GitHub issue 254). Settings keys are permanent identifiers (AGENTS.md invariants): never rename one, and never reuse a retired key for a different meaning. Tool behaviors live in [tools.md](tools.md), the palette in [tool-palette.md](tool-palette.md), the brush engine in [brushes.md](brushes.md).

## How it works

- **Load once, at the first canvas.** Startup opens on the start panel with no document, and the options bar needs a canvas to apply values to, so `MainWindow::load_tool_settings` (main_window_tool_options.cpp) runs when the first document session arrives (`startup_tool_settings_pending_`), followed by `sync_tool_option_controls_from_canvas`. Until then `save_tool_settings` writes nothing: a save before the load would overwrite the stored values with the defaults donor's. Every later canvas inherits the window's mirrors (`add_document_session` and `activate_document_canvas`).
- **Save on change, debounced.** Controls call `schedule_save_tool_settings` (250 ms) or `save_tool_settings`; the close event flushes a pending save. Nothing runs per repaint.
- **Written by the control.** Auto-Select, its target and Transform Controls write their key from their own toggle, never from `save_tool_settings`: a click with the start panel up (no canvas to save from) still counts, and a canvas flag set directly (tests, the stress harness) never leaks. Transform Controls is app-wide: a click sets every open canvas, and the checkbox reads the key at startup, so the start panel and the first New Document show the stored state (GitHub issue 351 follow-up; `ui_move_transform_controls_persist_across_windows`, `ui_move_transform_controls_survive_new_document`).
- **The active tool** is stored as its hotkey command id (`tools/activeTool`, "tools.elliptical_marquee"; `tool_hotkey_id` in main_window_shared.hpp), never an enum index. `restore_startup_tool_selection` (constructor, after `create_actions`) checks the palette button and gives the flyout that member's face while the start panel shows; the first canvas then runs `activate_tool` so the group handler does the real switch (Eraser values, status hint). An unknown or missing token is Brush, the palette's built-in default.
- **Tools work with no document** (local-008, as in Photoshop). Palette tools and the flyout cycle commands are `register_tool_action`, not document actions: `update_document_action_state` disables them only under a preview dialog's edit lock, and `command_works_without_document` accepts them (`kWorksWithoutDocumentProperty`). With no canvas the group handler still sets `current_tool_`, the per-tool selection edge values, the Eraser/Brush settings set and the options bar, and writes only `tools/activeTool` (`save_active_tool_setting`; the full save needs a canvas). The next canvas takes `current_tool_` in `activate_document_canvas`, which also applies the active Brush or Eraser values; at startup the pending load runs first, then `activate_tool`. Test: `ui_tools_work_with_no_document_open`.
- **Foreground and background colors** are one application-wide pair (GitHub issue 339), held by MainWindow (`foreground_color_`, `background_color_`). Each canvas keeps a working copy because its tools paint from it: `activate_document_canvas` hands the pair to the incoming canvas (`apply_active_colors_to_canvas`), and `stash_active_colors` reads a changed copy back on `refresh_color_buttons` (every color command ends there), on a document switch and when the active document closes. So a new document, a switched-to document and the home screen after Close All all show the same pair. A palette document snaps its copy; that snap is not a change of the pair (`canvas_applied_*`). Quick Mask's black and white are never stashed. The pair is written as soon as it changes (`tools/foregroundColor`, `tools/backgroundColor`, "#rrggbb": canvas colors are 8-bit, `edit_color`) and read in the constructor, before the start panel shows; a missing or unreadable key is black over white.
- **Malformed keys.** `stored_int` reads a number only when it parses, clamped to the control's range; `stored_bool` accepts true/false/1/0. Anything else, and a tip or preset id the library no longer holds, is the default. A stored tip falls back to Round inside `set_active_brush_tip` without re-applying the tip's imported ABR flow and Airbrush over the stored values.
- **Tests:** `ui_active_tool_and_options_restore_on_next_launch` (three windows from one store: tool, flyout member, Brush, Eraser and Marquee values), `ui_tool_settings_fall_back_on_missing_or_malformed_keys`, `ui_startup_restores_stored_brush_and_gradient_settings`, `ui_colors_survive_closing_last_document_and_carry_to_new_documents`, `ui_colors_restore_on_next_launch`. The suite shares one settings store, so `cleanup_after_visual_test` (tests/ui/ui_test_support.cpp) clears `tools/activeTool`, the brush keys and the color pair around every test; a test that builds a second window inside itself sees the first window's saves, which is the behavior under test.

## The Type tool's font

The next launch starts the Type and Type Mask tools with the font family and style the user last used (GitHub issue 884). The options bar mirrors the selected text layer, so what it shows is not what gets stored:

- **Stored** (`MainWindow::remember_type_font`): a pick in the Font or Style list, with or without a text layer or an edit (from `QComboBox::activated`, which only a user's pick fires, never `currentFontChanged`); Ctrl+B or Ctrl+I taking a real face; Find Matching Font's Use Font; and new text when it is committed, with its first run's face. The untouched "Type" placeholder and cancelled text are not uses.
- **Never stored:** what the bar mirrors (a selected layer, an opened file, the caret), new words in an existing layer, a family that is not installed, scripts and unattended runs (`automation_is_editing`; a paused script's manual edits are the user's), the stress test (`type_font_memory_paused_`).
- **Restored when the options bar is built** (`show_startup_type_font`), not in `load_tool_settings`: that runs with the first document, whose text layer the bar may already mirror. No layer is touched. A family that is not installed gives the default font and style without a missing-font mark; a style the family lacks gives its Regular. The stored pair stays, so it is back when the font is.
- An unattended launch starts on the default font, so a script's or export's result does not depend on the user's last pick (`set_cli_automation_mode`).
- Within a session the bar follows the selected text layer and otherwise keeps what it last showed: opening a file whose active layer is text switches it, and a new document's text starts in that font and size, as in Photoshop (GitHub issue 816, Seth's decision).
- A command that edits text layers the user did not select never changes the bar: Resolve Missing Fonts, Replace All Missing Fonts, Update All Text Layers and Find and Replace Text leave the font, style, size, smoothing and an armed Vertical toggle alone unless a text layer is selected, which the bar then shows ([font-resolution-missing-fonts-passes.md](font-resolution-missing-fonts-passes.md#the-options-bar)).
- Tests: `ui_type_font_*` (tests/ui/type_font_memory_tests.cpp). `cleanup_after_visual_test` clears both keys.

## Deliberately not restored

Anything a user would read as "the tool is broken" on a fresh launch starts from its default:

- An in-progress Free Transform, Warp, Crop box or text edit (the Free Transform fields, pivot, link, interpolation mode aside, the Warp style and bend, the Crop W/H size fields).
- Quick Mask mode and a temporary tool (the spacebar Hand, the Alt eyedropper, the Zoom modifier): canvas state, never written.
- The selection combine mode (New/Add/Subtract/Intersect), the vector Combine operation (New Layer/Add/Subtract/...), the Patch tool's Mode and Transparent (retired keys `tools/patchMode` and `tools/patchTransparent`, [healing.md](healing.md)), Content-Aware Move's Mode (never stored, [content-aware-move.md](content-aware-move.md)), the Align To choice (retired `tools/alignTo`, [alignment.md](alignment.md)).
- The Marquee and shape Style rows (Normal/Fixed Ratio/Fixed Size with their W/H): a persisted Fixed Size silently resizes the first drag.
- Round and Square brush dynamics (session values, [brush-dynamics.md](brush-dynamics.md)), the Mixer "useful combinations" row (derived from Wet/Load/Mix).
- The Type tool's size, color, alignment and orientation: they mirror the selected text layer. Its font and style are [restored](#the-type-tools-font).

## Inventory

Every options-bar control, in bar order, and whether the next launch restores it. Keys under `tools/` unless noted.

| Tool | Control (object name) | Key | Restored |
|---|---|---|---|
| all | active tool (`tool*Action`, flyout member) | `activeTool` | yes |
| all | foreground and background colors (`foregroundColorButton`, `backgroundColorButton`) | `foregroundColor`, `backgroundColor` | yes (issue 339) |
| Move | Auto-Select (`moveAutoSelectCheck`) | `moveAutoSelect` | yes |
| Move | Auto-Select target (`moveAutoSelectTargetCombo`) | `moveAutoSelectTarget` | yes |
| Move | Transform Controls (`moveShowTransformControlsCheck`) | `showTransformControls` | yes |
| Move | Snap (`moveSnapCheck`) | `view/snapEnabled` (View > Snap) | yes |
| Move | Align / Distribute buttons, Align To | commands; `alignTo` retired | no (session) |
| Free Transform | Pivot, link, Apply/Cancel, Warp style/bend | none | no (session) |
| Free Transform | Interpolation (`freeTransformInterpolationCombo`) | `transformInterpolation` | yes |
| Marquee, Lasso, Polygonal, Wand, Quick, Object, Selection Brush (Add and Subtract only) | selection mode (`selection*ModeAction`) | none | no (session) |
| Marquee, Elliptical, Lasso, Polygonal, Magnetic, Wand, Quick, Object, Content-Aware Move | Feather (`selectionFeatherSpin`) | `<tool>Feather` per tool | yes |
| same, Quick Select aside | Anti-alias (`selectionAntiAliasCheck`) | `<tool>AntiAlias` per tool | yes |
| Marquee | Radius (`selectionCornerRadiusSpin`) | `marqueeCornerRadius` | yes |
| Marquee, Elliptical | Style, W, H (`selectionStyleCombo`, `selectionRatio*`, `selectionFixed*`) | none | no (session) |
| Magnetic Lasso | Width, Contrast, Frequency (`magneticLasso*Spin`) | `magneticLassoWidth`, `...EdgeContrast`, `...Frequency` | yes |
| Magic Wand | Tolerance, Contiguous, Sample All Layers | `wandTolerance`, `wandContiguous`, `wandSampleAllLayers` | yes |
| Magic Wand | Sample (`wandSampleSizeCombo`, GitHub issue 435; its own setting, not the Pick tool's Size) | `wandSampleSize` (Point Sample when missing) | yes |
| Quick Select | Size, Sample All Layers, Enhance Edge | `quickSelectSize`, `...SampleAllLayers`, `...EnhanceEdge` | yes |
| Selection Brush | Size, Hardness, Overlay color and opacity (`selectionBrushSizeSpin`/`Slider`, `selectionBrushHardnessSpin`, `selectionBrushOverlayColorButton`, `selectionBrushOverlayOpacitySpin`; [selection-brush.md](selection-brush.md)) | `selectionBrushSize`, `selectionBrushHardness`, `selectionBrushOverlayColor`, `selectionBrushOverlayOpacity` | yes |
| Object Selection | Sample All Layers, Model | `objectSelectSampleAllLayers`, `objectSelectModel` | yes |
| Crop | Preset list (`cropPresetCombo`: the style and the ratio W/H it sets), Delete Cropped Pixels, Delete Layers | `cropStyle`, `cropRatioWidth`, `cropRatioHeight`, `cropDeletePixels`, `cropDeleteLayers` | yes |
| Crop | saved presets (Save Preset / Delete Preset in the Preset list; [crop-tool.md](crop-tool.md)) | `cropUserPresets` (JSON) | yes |
| Crop | Crop options popup: Show Cropped Area, shield on, color, opacity (`cropOptionsButton`) | `cropShowCroppedArea`, `cropShieldEnabled`, `cropShieldColor`, `cropShieldOpacity` | yes |
| Crop | Crop options popup: Move Image Under Crop Box (`cropMoveImageAction`; [crop-tool.md](crop-tool.md#move-image-under-crop-box)) | `cropMoveImageUnderBox` | yes |
| Crop | Size W/H, the Preset list's shown row, the swap buttons, Apply/Cancel | none (live box; row derived) | no (session) |
| Ruler | line, X/Y/W/H/A/L1/L2 readout, Straighten Layer, Straighten Image, Clear | none (view overlay) | no (session) |
| Perspective Crop | Show Grid (`perspectiveCropShowGridCheck`) | `perspectiveCropShowGrid` | yes |
| Perspective Crop | W, H, Resolution, Front Image, Clear, Turn, Apply/Cancel (`perspectiveCrop*`) | none | no (session) |
| Crop | Overlay, Turn Overlay, Always / While Dragging (`cropOverlayCombo`; `cropOverlayTurnAction` and the show choice in the Crop options menu) | `cropOverlay` (token), `cropOverlayOrientation`, `cropOverlayShow` | yes |
| Artboard | Size preset, W, H, Background, Auto-nest | `artboardWidth`, `artboardHeight`, `artboardBackground`, `artboardBackgroundColor`, `artboardAutoNest` | yes |
| Brush family | Preset (`brushPresetCombo`, built-in presets) | `brushPreset` | yes |
| Brush family | Size (`brushSizeSpin`, slider) | `brushSize` | yes |
| Brush | Mode (`brushModeCombo`) | `brushMode` | yes |
| Brush family | Opacity (`brushOpacitySpin`; [exact alpha](#exact-alpha-in-opacity)) | `brushOpacity`, `brushOpacityAlpha` | yes |
| Brush family | Soft (`brushSoftnessSpin`) | `brushSoftness` | yes |
| Brush, Pattern Stamp | Flow (`brushFlowSpin`) | `brushFlow` | yes |
| Brush | Airbrush (`brushAirbrushCheck`) | `brushAirbrush` | yes |
| Brush, Mixer, Eraser | Smooth and its four options | `brushSmoothing`, `...PulledString`, `...CatchUp`, `...CatchUpEnd`, `...ZoomAdjust` | yes |
| Brush | Show Outline, Show Overlay and Overlay Opacity (`brushOutlineAction`, `brushOverlayAction`, `brushOverlayOpacitySpin` in the Smoothing gear) | `brushOutline`, `brushOverlay`, `brushOverlayOpacity` | yes |
| every brush-footprint tool | Auto close when you draw (`canvasBrushPanelAutoCloseAction`, the gear of the [brush settings panel](canvas-context-menu.md)) | `brushPanelAutoClose` (on when missing; written by the click) | yes |
| Brush, Mixer, Pattern Stamp, Eraser, Color Replacement, Background Eraser | Tip (`BrushTipPicker`) | `brushTip` | yes |
| Brush | Dynamics button | per-tip sidecar; Round/Square session | sidecar |
| Eraser, Background Eraser | Size, Opacity, Soft (own set; the Background Eraser shows Size and Soft and shares them) | `eraserSize`, `eraserOpacity`, `eraserOpacityAlpha`, `eraserSoftness` | yes |
| Mixer Brush | Wet, Load, Mix, Flow, Sample All Layers | `mixerWet`, `mixerLoad`, `mixerMix`, `mixerFlow`, `mixerSampleAllLayers` | yes |
| Pattern Stamp | Pattern (by pattern id), Aligned | `patternStampPatternId`, `patternStampAligned` | yes |
| Clone | Aligned | `cloneAligned` | yes |
| Clone, Healing, Spot Healing, Patch, Content-Aware Move | Sample (`retouchSampleLayersCombo`: Current Layer, Current & Below, All Layers) | `retouchSampleLayers` (token; the older bool `retouchSampleAllLayers` is still written and maps on first read) | yes |
| Clone, Healing, Spot Healing, Patch, Content-Aware Move | Ignore Adjustment Layers (`retouchIgnoreAdjustmentsCheck`) | `retouchIgnoreAdjustments` | yes |
| Healing | Diffusion | `healingDiffusion` | yes |
| Healing | Mode (`healingModeCombo`) | `healingMode` (token) | yes |
| Patch | Mode, Transparent | retired keys | no (session) |
| Content-Aware Move | Mode (`contentAwareMoveModeCombo`) | none | no (session) |
| Content-Aware Move | Destination (`contentAwareMoveDestinationCombo`: Current Layer, New Layer) | `contentAwareMoveDestination` (token) | yes |
| Content-Aware Move | Object Selection (`contentAwareMoveObjectSelectionCheck`; builds with the Object Selection model only) | `contentAwareMoveObjectSelection` (default off) | yes |
| Color Replacement | Mode, Sampling, Limits (`colorReplaceModeCombo`, `colorReplaceSamplingCombo`, `colorReplaceLimitsCombo`; tokens, [color-replacement.md](color-replacement.md)) | `colorReplaceMode`, `colorReplaceSampling`, `colorReplaceLimits` | yes |
| Color Replacement | Tolerance, Anti-alias (`colorReplaceToleranceSpin`, `colorReplaceAntiAliasCheck`); Size and Soft are the Brush family's | `colorReplaceTolerance`, `colorReplaceAntiAlias` | yes |
| Background Eraser | Sampling, Limits, Tolerance, Protect Foreground Color (`backgroundEraserSamplingCombo`, `backgroundEraserLimitsCombo`, `backgroundEraserToleranceSpin`, `backgroundEraserProtectForegroundCheck`; tokens, [eraser-tools.md](eraser-tools.md)) | `backgroundEraserSampling`, `backgroundEraserLimits`, `backgroundEraserTolerance`, `backgroundEraserProtectForeground` | yes |
| Magic Eraser | Tolerance, Anti-alias, Contiguous, Sample All Layers, Opacity (`magicEraserToleranceSpin`, `magicEraserAntiAliasCheck`, `magicEraserContiguousCheck`, `magicEraserSampleAllLayersCheck`, `magicEraserOpacitySpin`) | `magicEraserTolerance`, `magicEraserAntiAlias`, `magicEraserContiguous`, `magicEraserSampleAllLayers`, `magicEraserOpacity` | yes |
| Red Eye | Pupil Size, Darken Amount (`redEyePupilSizeSpin`/`Slider`, `redEyeDarkenAmountSpin`/`Slider`) | `redEyePupilSize`, `redEyeDarkenAmount` | yes |
| Dodge, Burn | Strength, Range, Protect Tones | `localAdjustmentStrength`, `localToneRange`, `localProtectTones` | yes |
| Smudge | Strength (`smudgeStrengthSpin`, 0..100, default 50; replaces Opacity on its bar) | `smudgeStrength` | yes |
| Sponge | Mode, Vibrance | `spongeMode`, `spongeVibrance` | yes |
| Gradient | Method, Opacity, Reverse, gradient stops | `gradientMethod`, `gradientOpacity`, `gradientReverse`, `gradientUseCustomStops`, `gradientStops`, `gradientDefinition` (two tracks; [gradients.md](gradients.md#grd-files)) | yes |
| Gradient | Mode (`gradientModeCombo`: Pixels, Fill Layer; [gradients.md](gradients.md#gradient-tool-fill-layer-mode)) | `gradientMode` (token) | yes |
| Fill | Opacity, Soft, Tol, Contiguous | `fillOpacity`, `fillSoftness`, `fillTolerance`, `fillContiguous` | yes |
| Line, Rect, Ellipse, Pen, Polygon, Custom Shape | Mode (Shape/Path/Pixels) | `vectorToolMode` | yes |
| same | Fill and Stroke paint (by pattern/gradient id), Stroke width (0 = off; stored as Stroke on plus the last real width), Line weight. Shape and Pixels modes share them (GitHub issue 716) | `vectorFill*`, `vectorStroke*`, `vectorLineWeight` | yes |
| same, Path/Direct Select | Combine (`vectorCombineCombo`) | none | no (session) |
| Line | arrowheads (`lineArrow*Button`) | `lineArrowStart`, `lineArrowEnd` | yes |
| Rect, Ellipse, Polygon, Custom Shape | Fill only / Stroke only / Both (`shapeDraw*Button`; GitHub issue 716) | none of their own: they are the fill's none and the stroke's switch (`vectorFillKind`, `vectorStrokeEnabled`). `shapeFill` is still written (true while a fill is drawn) | yes |
| same | stroke alignment (`vectorStrokeAlignCombo`) | `vectorStrokeAlign` (token: `inside`, `center`, `outside`; absent is Inside). `vectorFillFollowsForeground` and `vectorStrokeFollowsForeground` belong to one unreleased build: read once (a part that painted in the foreground color becomes that color) and written false | yes |
| same (Pixels) | Opacity, Soft (`shapePixelOpacitySpin`, `shapePixelSoftSpin`) | the brush family's `brushOpacity`, `brushOpacityAlpha`, `brushSoftness` (mirrors of those fields) | yes |
| Rectangle | Radius (`shapeCornerRadiusSpin`) | `shapeCornerRadius` | yes |
| Rect, Ellipse, Custom Shape (every mode) | Style, its ratio pair and its pixel pair (`shapeStyleCombo`, `shapeRatio*`, `shapeFixed*`); the pixel pair also edits the selected or pending shape's size, on the Polygon too | none | no (session) |
| Pen | Auto Add/Delete | `penAutoAddDelete` | yes |
| Polygon | Sides, Star inset, Radius (`polygonCornerRadiusSpin`, GitHub #798) | `polygonSides`, `polygonStarInset`, `polygonCornerRadius` | yes |
| Polygon | a star's Inner radius, Left curve and Right curve (GitHub #820): no bar field, set from the Properties rows of a selected star while the tool is active ([vector-tools-polygons.md](vector-tools-polygons.md#a-stars-inner-radius-and-curved-sides)) | `polygonInnerRadius`, `polygonLeftCurve`, `polygonRightCurve` | yes |
| Custom Shape | Shape (by shape id) | `customShapeId` | yes |
| Type, Type Mask | Font, Style (`textFontCombo`, `textStyleCombo`) | `textFontFamily`, `textFontStyle` (empty: Regular) | yes (issue 884; [rules](#the-type-tools-font)) |
| Type | Size, Color, alignment, orientation | none | no (layer state) |
| Type | Smoothing (`textSmoothingCombo`) | `textSmoothing` | yes |
| Pick | Size, Layer, Sets, Show Sample Ring, Pick Opacity | `eyedropperSampleSize`, `eyedropperSampleLayers` (five-way token; the older bool `eyedropperSampleAllLayers` is still written and maps on first read), `eyedropperPicksBackground`, `eyedropperShowSampleRing`, `eyedropperPicksOpacity` (off when missing) | yes |
| Zoom | Zoom In/Out, Scrubby | `zoomToolZoomsOut`, `zoomScrubby` | yes |

The keys the May 2026 brush reset retired (`brushSize`, `brushOpacity`, `brushSoftness`, `brushTip`, `brushPreset`, `eraserOpacity`, `eraserSoftness`) carry their old meaning and are back in use; `brushBuildUp` stays retired, `brushAirbrush` replaces it.

## Exact alpha in Opacity

A whole percentage reaches only 101 of the 256 alpha values: 99% is 252 and 100% is 255. The painting tools' Opacity, the shape tools' Pixels-mode copy and the Layers panel's Opacity therefore also take an exact alpha in hex, `#` and one or two digits: `#FE` is 254 (GitHub issue 891). Flow, a layer's Fill, the Gradient, Fill, Magic Eraser and Selection Brush opacities and the dialogs take percentages only.

- **`OpacityValue`** (src/ui/opacity_value.hpp) is the setting: a percentage, or an alpha no percentage gives. It is always canonical (`#80` is 50%, `#FF` is 100%), so equal settings compare equal and `is_exact()` alone decides what a field shows. A percentage computes what the integer did before the type existed: `unit()` stays percent / 100, `alpha()` rounds half up. Test `is_zero()` and `is_opaque()`, never `percent()`: `#FE` rounds to 100.
- **`OpacitySpinBox`** (src/ui/opacity_spin_box.hpp) is the field. Read `opacity()`, write `set_opacity()`, listen to `opacity_changed`; `value()` and `setValue()` keep working for percentages, but `setValue(100)` on a field holding `#FE` changes nothing, because QSpinBox compares the rounded numbers. Shared field code (the popup slider and quick values, scrubbing, the Esc revert in dialog_utils.cpp) goes through `set_opacity`. The percent sign is the box's suffix and is dropped while the value is exact.
- The slider, scrubs, arrow keys, wheel, number keys and presets set whole percentages and replace an exact value; the first step goes to the percentage beside it. A visit, Tab or Enter without a change keeps it, and refreshing the Layers panel never writes a value back.
- **Settings:** `brushOpacity` and `eraserOpacity` keep a valid percentage (rounded) for older builds. `brushOpacityAlpha` and `eraserOpacityAlpha` hold the exact alpha and are absent for a percentage. An alpha that does not round to the stored percentage is stale (an older build changed the percentage) and is ignored.
- With Pick Opacity on, a color pick sets the brush family's Opacity to the alpha it read ([pick-tool.md](pick-tool.md#alpha-and-pick-opacity)).
- One stroke paints the exact alpha; a second one over it adds to the first, as at any opacity, and `#FE` reaches 255. Scripts and brush presets take whole percentages.
- Tests: `ui_exact_opacity_*` (tests/ui/exact_opacity_tests.cpp).
