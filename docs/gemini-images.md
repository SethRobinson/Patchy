# Gemini Image Tools

Plugins > Companions > Gemini Image Tools via API Key (built-in) (`pluginsGeminiImagesAction`, command `plugins.gemini_images`, unbound; on wasm a [desktop-only command](wasm.md#desktop-only-commands)) is [OpenAI Image Tools](openai-images.md) for Google's Nano Banana 3, with the user's own Gemini API key. One dialog class serves both (`OpenAiImagesDialog` with an `ImageToolsProvider`, `src/ui/image_tools_provider.hpp`), so everything openai-images.md says about the dialog, the seams, variations and results holds here unless this page says otherwise. Binding rules: [legal-constraints.md](legal-constraints.md#prompt-driven-image-generation) and its [record](patent-research-generative.md); read both before changing Edit, Remove, Expand, Extract or Animate.

Code: `src/ui/gemini_images.{hpp,cpp}` (request bodies, reply parsing, errors, key names, `gemini::Client`), the dialog and `src/ui/main_window_openai_images.cpp` shared with OpenAI (the `provider` arguments only name layers and undo steps). `openai::ImageClient` is what the dialog asks of a service; image geometry stays in `openai::`. Tests: `tests/ui/gemini_images_tests.cpp`, with the stand-in server both test files share in `tests/ui/image_tools_test_support.hpp`.

**Not run against Google yet** (2026-12-22): no Gemini key was available, so the request shapes come from Google's documentation and every test uses the local stand-in. Before relying on a tab, run it once with a paid key; Expand and Edit with reference images depend most on how the model really behaves.

## What differs from OpenAI's dialog

- **Names**: every widget is created under its `openAiImages...` name and renamed to `geminiImages...` at the end of `build_ui`; names given later go through `named()`. Settings live in the group `geminiImages/` with the same keys, plus `/resolution` and `/upscaleResolution`; `/quality` holds the thinking level. Layers and undo steps say Gemini.
- **Tabs**: Create, Edit, Remove, Expand, Upscale, Extract, Animate, Describe, Config. `Tab` values say what a tab is, not where it stands: go through `tab_index` and `current_tab`. The dialog opens at least as wide as its tab bar needs.
- **Key**: credential or keychain item `com.rtsoft.patchy.gemini`, or the file `<per-user app data>/gemini-api-key` (persisted names); `GEMINI_API_KEY` when nothing is remembered. It is sent in the `x-goog-api-key` header, never in the address. Check Key lists the models (`GET /models`).
- **Config**: one model, and Thinking (Automatic, Minimal, Medium, High; `generation_config.thinking_level`, left out for Automatic) in place of Quality.
- **Models**: Google has "latest" aliases for text models only. Describe uses `gemini-flash-latest` (`kDescribeModel`); the image model is pinned to `gemini-nano-banana-3` (`kImageModel`), since no image alias exists.
- **Variations**: the API returns one picture per request, so N variations are N requests at once. What arrives is kept when others fail, and the status line says how many failed and why.
- **References**: up to 14 (12 on an Edit with a selection, 13 on an Edit of the whole picture and an Animate from an image).

## Tabs

- **Create**: Size offers Match the canvas (the nearest shape the model draws, `nearest_aspect_ratio`, scaled to fit), five fixed shapes, or the model's choice; Resolution is 1K (default), 2K, 4K or 8K; Background as in OpenAI's Create.
- <a id="edit"></a>**Edit**: with a selection and no reference images, a hard mask: white over the selection dilated by three seam bands (`hard_mask` of `masked_edit_images`), black elsewhere, sent as `reference_type: mask` beside the picture as `base_image`. A mask never goes with reference images, so with them the request holds the picture, the references and, last, a copy of the picture with the selection outlined in red (`markup_overlay` drawn on it, `kMarkedCopyInstructions`); that form needs a prompt. With nothing selected the whole picture and the prompt go alone. Always `background: opaque`.
- **Remove**: the same mask and the fixed `kRemovePrompt`.
- **Expand**: as OpenAI's: the frame alone, its new area transparent, no mask and never an aspect ratio in the request (the answer follows the frame's shape).
- <a id="upscale"></a>**Upscale**: the visible image or the active layer at full size, alone, through the API's upscale task (which refuses a prompt or an aspect ratio), to 2K, 4K or 8K. The result opens as a new document. `upscale_problem` says what the API would refuse: a side under 16 or over 16384 px, more than 8192x8192 px in all, a shape beyond 8:1, or 8K from less than a 2K picture. An opaque picture whose PNG passes 60 MB goes as a JPEG, since a request holds 100 MB.
- <a id="extract"></a>**Extract**, on the whole visible image, ignoring the selection:
  - **Cut out an object**: the user's words inside the fixed `cut_out_prompt` with `background: transparent`. The returned pixels become a layer at their place on the canvas, with variations. They are the model's own drawing, so fine detail can differ.
  - **Split into layers**: a fixed instruction (`split_layers_prompt`) with up to 5 elements the user typed, one per line, or none for the model's choice. High thinking unless the user picked a level, and no `background` in the request: "transparent" would clear the background layer too. The 3 to 6 pictures become a folder "Gemini Layers" in one undo step (`add_image_tools_split_layers`), the filled-in background at the bottom, each layer trimmed to what it draws. The typed names are used only when the count matches.
  - Google advises naming the source's exact aspect ratio, or the layers drift: `own_aspect_ratio` names it when the model draws that shape and leaves it out otherwise (the answer then follows the picture sent), and the result is scaled to the canvas. The picture is never padded into a frame of one of the model's shapes ([legal entry](legal-constraints.md#prompt-driven-image-generation)).
- **Animate**: always the full-color sheet (no GIF mode), in a grid the model can draw with square panels (2x2, 3x2, 3x3, 4x3, 4x4), at the smallest resolution whose panels reach the frame size.
- **Describe**: `kDescribeInstructions`, as OpenAI's.

Edit, Remove, Expand, Cut Out and Split ask for 1K or 2K by the size of the picture sent (`resolution_for`), which is at most 2560x1440 px or 2048 px on a side.

## API facts this code relies on (Google's documentation, 2026-12-22)

- `POST https://generativelanguage.googleapis.com/v1beta/interactions` with the header `Api-Revision: 2026-05-20`; Patchy always sends `store: false`. `PATCHY_GEMINI_BASE_URL` replaces the base address.
- The reply's pictures are `image` parts in `model_output` steps. `thought` steps hold drafts and are skipped. A refusal may come as an error status or as a failed interaction with HTTP 200 and `errors`.
- Shapes: 1:1, 1:4, 1:8, 2:3, 3:2, 3:4, 4:1, 4:3, 4:5, 5:4, 8:1, 9:16, 16:9, 21:9. Without one, the output follows the input picture.
- Transparent output needs PNG. Empty areas can hold traces with alpha 1 to 5; `without_alpha_traces` clears them. Prompts must not mention a checkerboard or a white background.
- Nano Banana 3 has no free tier: a key without billing is refused, and the error line links to the billing page.
- Google puts an invisible SynthID watermark in every picture it returns.
- Splits and 4K or 8K pictures can take minutes; the timeout is 10 minutes.

## Not done yet

SVG output, search grounding, multi-turn edits (they would need Google to store the request), and upscaling several pictures in one request.
