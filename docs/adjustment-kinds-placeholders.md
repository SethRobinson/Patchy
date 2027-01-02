# Adjustment placeholders take no pixels

An adjustment Patchy keeps without applying it ([adjustment-kinds.md](adjustment-kinds.md#placeholders)) is a pixel layer in the model, but its saved record is an adjustment and Photoshop shows no pixels put on one. So nothing that writes a layer's pixels may take it (GitHub issue 894, follow-up).

## The rule

`layer_is_adjustment_placeholder(layer)` (`core/adjustment_layer.hpp`) is the one test: a pixel layer with a `patchy.adjustment.placeholder_kind`. Never test a list of kinds: a kind Patchy learns to apply stops setting the mark, and the rule lets go of it. `adjustment_placeholder_pixels_message()` (`ui/main_window_shared.hpp`) is the one answer; a merge onto a placeholder has its own (`MainWindow::report_merge_onto_adjustment_placeholder`).

A refusal records no undo step, leaves the document unmodified and bumps no layer revision, so test through const access and before any snapshot. Put the test before a check for an empty layer or a channel count, whose older message would say the wrong thing.

Where it is asked:

- Canvas tools: `CanvasWidget::begin_edit` and `can_begin_pixel_edit`, after the lock and mask branches, so the layer's mask still paints.
- Selected pixels: `begin_free_transform`, which the Move tool's drag uses too (the Free Transform commands leave its answer up, `transform_refusal_names_kept_adjustment`). Moving, transforming or flipping the whole layer is allowed.
- Filters and destructive adjustments: `MainWindow::prompt_rasterize_procedural_layer`, the gate they share (Camera Raw Filter, Liquify, Filter Gallery, Perspective Planes, the G'MIC menu).
- Commands with their own checks: Fill, Stroke, Fill Path, Stroke Path, Apply Layer Mask (it would discard the adjustment's mask), Snap Layer to Palette, Add Invisible Watermark, 8BF plug-ins, OpenAI and Gemini results written to the active layer.
- Merge Down: refused when the layer that would receive the pixels is a placeholder. The preserving planner (`layer_merge.cpp`) keeps placeholders as they are.
- Scripts and MCP: `ScriptEngineHost::refuse_adjustment_placeholder_pixels` throws the message. A new call that writes pixels asks it before `prepare_mutation`.

A new tool or command that writes the active layer's pixels needs the test too, and a line in `tests/ui/adjustment_placeholder_tests.cpp`.

The not-allowed cursor follows the [hover cursor rule](ui-conventions.md#canvas-hover-cursors): the Clone Stamp, Healing Brush, Patch and Content-Aware Move show it, as over a locked layer. The other painting tools keep their pointer and answer in the status bar.

## Paint from an older Patchy

Patchy up to 2026 let paint land there. Such a file opens with the paint and saves it unchanged, beside the adjustment's block. No new paint is taken.

- Copy, Layer via Copy, Cut and Layer via Cut lift the pixels to an ordinary layer.
- Clear removes them. Cut, Layer via Cut and Clear call `empty_cleared_adjustment_placeholder`: once no visible pixel is left the layer is empty again, and the next save writes the adjustment record. Clear on an empty placeholder is "Nothing to clear".
- `default_non_group_layer_id` ranks a placeholder with the adjustment layers, painted or not, so a file opens with a picture layer active.
