# Features and compatibility

[Back to Patchy](../README.md) | [Screenshot gallery](screenshots.md)

Related documents:

- [Painting, selections, and retouching](features-painting.md): painting and retouching tools, brushes, transforms, selections, filters, guides and measurement, and pen input
- [Files and formats](features-files.md): multiple documents, templates, import, recovery, Export for Web, the formats Patchy reads and writes, camera raw and HDR photos, PDF documents, and what layered files from other editors keep
- [PDF documents](features-files-pdf.md): the PDF viewer, Print as Book, Import PDF and PDF export
- [Platforms, privacy, and interface](features-interface.md): supported platforms, privacy and file metadata, panels, Search Commands, screen modes, customization, menus, languages and themes
- [Vectors and typography](features-vectors.md): the pen and shape tools, Shape Appearance, paths, vector preview, image tracing, point, paragraph, area and path text, fonts, Find and Replace Text, text recognition and Find Matching Font

## Photoshop documents and non-destructive editing

- Open and save layered PSD and PSB files with groups, masks, clipping masks, saved alpha and spot channels, text objects, Fill Opacity, the full Photoshop blend mode set, layer styles and more
- 8, 16, and 32-bit (linear HDR) editing: 16/32-bit PSD/PSB edit and save at depth, Image > Mode converts (leaving 32 bits offers HDR Toning). 16-bit PNG and TIFF open and export at 16 bits; 32-bit documents export float TIFF. At 32 bits the color windows and Color panel show linear values and Intensity (stops, swatches); paint, gradients and the Eyedropper keep values over 1.0. The browser build stops at 16 bits, converting 32-bit files to 16
- CMYK, Grayscale, Lab, Bitmap, Indexed, Duotone and Multichannel Photoshop documents convert to RGB on open. Eligible layered saves retain their source color mode. Untagged 8-bit and 16-bit grayscale use Dot Gain 20%. Untagged 32-bit grayscale retains linear shadows and HDR highlights.
- An opaque Background layer locks position and transparency like Photoshop's, so the Eraser paints the background color, and Image > Flatten Image merges the visible layers into it; a click on its padlock in the Layers panel makes it an ordinary layer
- Transparent flat images (PNG, WebP...) open as a transparent layer; a Preferences option opens their alpha as a layer mask
- Non-destructive adjustment layers (Levels, Curves, Hue/Saturation, Color Balance, Brightness/Contrast, Invert, Posterize, Threshold, Exposure, Channel Mixer, Photo Filter, Gradient Map, Black & White, Color Lookup (.cube, .3dl or embedded), Selective Color, and Vibrance) with live preview, editable settings, native PSD data, presets with .acv, .ahu, .alv and .blw import/export; each also applies from Image > Adjustments. Imported Gradient Maps support RGB, CMYK, grayscale and Lab stops. Curves, Levels, Invert, Posterize, Threshold and Brightness/Contrast use native Lab channels over an unchanged opaque background in supported 8/16-bit PSDs
- Shadow and highlight clipping shown on the canvas while you adjust: in Levels, hold Alt and drag the black or white input slider; in Curves, use the Shadows, Highlights and Both buttons. A single color channel tab shows that channel's clipping
- One-step Image > Adjustments with no dialog: Invert (Ctrl+I), Auto Tone, Auto Contrast, Auto Color and Auto All. Auto Color removes a color cast the way Photoshop's does, from the image's darkest, lightest and neutral midtone colors, and keeps a dark scene dark
- Smart Objects: place files (several at once with File > Place Embedded or Place Linked, one layer each, one undo step) or convert layers to embedded or linked smart objects, edit or replace their contents (SVG and the like in your default app), transform them non-destructively, and build native Smart Filter stacks (blur, sharpen, noise, distort, stylize, pixelate, render, adjustments) with paintable shared masks and per-filter blending; scripts can list, add, hide, reorder and edit Smart Filters too
- Linked files and Krita file layers on a network server open only from servers you allow, so a downloaded document cannot make Patchy connect to an unknown server
- Use Global Light links the angle of shadows and the lighting of Bevel & Emboss across layers. Pasted styles use the destination document’s light.
- Style Presets... at the top of the Layers panel's fx menu, Layer > Layer Styles and a layer's right-click Layer Styles menu opens the Layer Style dialog on your saved and imported styles
- A + button beside the Pattern Overlay and Bevel Texture pattern pickers in Layer Style saves a pattern that came with a document as a preset in your pattern library
- A layer style or shape that uses a pattern the file does not carry is drawn with the pattern from your pattern library, and the next save puts the pattern in the file
- Layer style, pattern and gradient preset libraries with .asl, .pat and .grd import/export (.asl and .pat files up to 512 MB, with progress and Cancel on large ones), 39 built-in styles (grid or list; your own saved default per effect, with a way back to the built-in one; round angle dials; a live preview swatch of the current style, on letters for a text layer and a square otherwise), 20 CC0 photo textures, and Edit > Define New Preset > Define Pattern to make a pattern from the open image or the selected rectangle of it; a contour editor for Bevel, Drop Shadow, Inner Shadow, Inner Glow, Outer Glow and Satin (points, corners, Input and Output in percent, live preview) with saved contours (a new one starts from a straight line; the pickers open as a grid of curves), a Contour Manager and Photoshop .shc load/save; Edit > Presets opens all managers, Shapes Manager (.csh, grids, resizable picker, 878 game-icons.net shapes)
- Photoshop layer styles: Noise on Drop Shadow, Inner Shadow, Outer Glow and Inner Glow; an Outer Glow or Inner Glow filled with a color or an editable gradient; Horizontal and Vertical Offset for Pattern Overlay and Bevel Texture; the Smooth and Stripes gradient methods beside Classic, Perceptual and Linear, for every gradient; a Shape Burst gradient style for Stroke, which runs the gradient across the stroke's width along the layer's outline. Precise Inner Glows render with their saved Range, Size and Choke. CMYK Channel Mixer layers can mix all four ink plates. In 32-bit documents, Photo Filter, Exposure and legacy Brightness/Contrast preserve HDR values.
- Blend If in Layer Style > Blending Options: This Layer and Underlying Layer sliders for Gray, Red, Green or Blue show a layer only where its own pixels, or the pixels under it, fall in a range of tones; Alt-drag splits a slider handle for a soft transition, and the ranges are kept in PSDs
- Continuous long shadows for type and shapes (a normal drop shadow in Photoshop; [example](screenshots.md))
- Warp Transform tool and Warp Text with all 15 Photoshop warp styles and live preview; Warp Transform adds a Cylinder style that wraps a layer like a label round a can, and a Bend slider on its options bar that reshapes any style live as you drag

## Pixel art and game assets

- Palettized (indexed color) editing mode for pixel art: paint constrained to a palette, quantize with optional dithering, built-in retro palettes (NES, C64, Game Boy, PICO-8, and more), palette files (.pal/.gpl/.hex/.act/.aco/.ase), and exact indexed PNG-8 and 2/4/8-bit BMP export. Layers, styles and effects keep working, unlike Photoshop's indexed mode
- Named palette colors appear in the Palette panel, color picker, Info panel and eyedropper readout. Rename swatches, preserve names through GPL, PSD, and indexed PNG round trips, and manage palettes through scripts
- Pixel-art and game-dev extras: seamless texture authoring (live tile preview, in-canvas tiling, seam shifting), sprite sheet and numbered image sequence export/import, animated GIF, WebP and PNG import/export (frames become layers with timings in their names, visible layers save as a looping animation, a layer named "all" is drawn in every frame as a shared background or overlay, a group named "all" makes each layer inside it a frame while its effects, mask and clipping apply to all of them, previewed by the film button or Image > Animation Preview, with delay presets and options to play in reverse, play only the selected layers, or keep earlier frames so each frame adds to the ones before it, which the animated exports can write too), and flat and web exports with pixel scaling, resizing, edge trimming and background fill

## Color and print

- CMYK ink percentages in the color picker (with a gamut warning and the closest printable color) and the Info panel, converted through an ICC profile: a bundled ISO Coated v2 profile by default, or an installed or chosen one (Preferences > Application > CMYK). CMYK swatches in `.aco` and `.ase` files import through the same profile
- View > Proof > Proof Colors shows the canvas as that profile would print it (and lists the Cyan, Magenta, Yellow and Black plates in the Channels panel), and View > Proof > Gamut Warning paints colors it cannot reproduce flat gray. Both are views only: pixels, saves and exports are unchanged
- Image > Mode > CMYK Proof keeps a document in that proof view and makes JPEG, TIFF and flattened PDF saves CMYK by default. CMYK JPEG, TIFF and PSD files open through their embedded profile into CMYK Proof, with one notice that names the profile, says when it differs from the working profile and which saves write CMYK; it can be turned off there or in Preferences > Application > CMYK. Documents are still edited in RGB
- File > Export writes JPEG, TIFF and flattened PDF in CMYK through that profile, with the profile embedded, for print shops, optionally with black text and grays on the black plate alone
- Channels panel: New Layer from Channel turns any channel or ink plate into a grayscale layer, and New Layer from Channel Color turns components and plates into colored layers that stack back into the image
- Channels panel eyes show or hide Red, Green and Blue (or the CMYK proof's plates) on the canvas, one channel in grayscale or several in color, pixels untouched; Ctrl+2 shows the composite and Ctrl+3 to Ctrl+5 one channel alone (to Ctrl+6 for CMYK Proof plates), keys shown on each row. Row thumbnails show each channel
- Files in another RGB profile (Display P3, Adobe RGB, ProPhoto) convert to sRGB when they open, with an import note; Preferences > Application can keep the file's values and profile instead, or ask for each file (Convert to sRGB or Keep Profile, with rendering intent and black point compensation). Edit > Convert to Color Profile converts a document's pixels to sRGB, an RGB profile installed on the computer or (on desktop) a profile file you choose, with a rendering intent and black point compensation, as one undo step

## Artboards

- Photoshop-style artboards: several canvases of different sizes in one document, each with a white, black, transparent or custom background, and layers that show only inside their artboard. Layers outside every artboard still render
- The Artboard tool (in the Move tool's flyout) draws, moves, copies (Alt-drag), resizes, and nudges artboards, and its + buttons add one beside the selected artboard. Size presets, Auto-Nest Layers, the Properties panel, and Layer > New commands (Artboard, Artboard from Group, Artboard from Layers, Convert Artboard to Group) cover the rest; Artboard from Layers... is in a layer's right-click New menu too and asks for the name and size, starting from the layers' bounds, and New Document can start with one
- Artboards open and save in Photoshop's own PSD format, export to PDF one page per artboard, export as separate files (File > Export > Artboards to Files), and print one sheet per artboard, optionally on paper the artboard's size. Affinity artboards import as artboards, and scripts can create and edit them

## Plug-ins, scripting, and AI control

- Windows runs 32-bit and 64-bit Photoshop filter plug-ins (.8bf). A plug-in processes an 8-bit copy of a 16-bit layer and Patchy applies the changed pixels at the layer's original depth. [Installing plug-ins](#installing-photoshop-plug-ins-windows).
- Over a hundred GEGL filters and About GEGL (Filter > GEGL Filters): [GEGL filters](gegl-filters.md)
- Batch Export checks output names against source files and other planned exports before writing. Data Merge renders CSV rows on a working copy so the template keeps its character formatting and Undo history.
- JavaScript scripting: a Script Manager (File > Scripts) with a tree of bundled and user scripts, an editor with live run status, per-script hotkeys (`@hotkey` or your own), a documented API for documents, layers, text, selections, pixels, filters, text recognition (reading the text in an image with the recognizer built into Windows or the downloaded PP-OCR models, as words and lines with their positions or as editable text layers), form dialogs, file pickers, interactive script windows (drawing surface, keys that never trigger Patchy's hotkeys, mouse and wheel, resizable, placed and remembered on screen, a close callback for clean-up), a discard call that ends a cancelled preview with no History step, view zoom and position for window captures, and batch processing, editable bundled examples from data merge to glitch effects and games, and --run-script with arguments for tools and AI agents (--headless for servers and CI). See the [scripting guide](../scripts/bundled/scripting-guide.md) (Help menu)
- Local AI control through the bundled MCP connector: pressure-aware brush strokes, brush presets, editable vector shapes and paths, palette controls, image previews, and persistent document sessions. Help > Set up AI Control has setup steps and prompts ([guide](ai-control.md)). Plugins > Companions starts apps that use it ([companions.md](companions.md))
- **OpenAI Image Tools via API Key** (Plugins > Companions, built-in). It uses your own OpenAI API key and is billed to your OpenAI account; nothing is sent until you click one of its action buttons ([openai-images.md](openai-images.md))
  - Create: type a prompt, optionally add reference images (the active layer, the visible image, files dropped or chosen, or the clipboard; numbered so the prompt can say "image 2", and used by Create, Edit and Animate), and each picture OpenAI returns becomes a new layer, with a transparent background if you ask for one
  - Edit and Remove redraw the selected area (from a prompt, or from its surroundings) on a new layer masked to the selection, or straight into the active layer. An Edge blend slider (0 to 100%) sets how far past the selection the result shows and how soft its edge is, adjustable after the result arrives; with several variations you click through them on the one result
  - Expand grows the canvas by the pixels you type or drag for each side and fills the new area on a new layer
  - Animate makes a short GIF animation from a prompt (optionally starting from a layer) and opens it with one layer per frame, in OpenAI's 256-color GIF mode or in full color from one generated sheet
  - Describe writes a detailed text description of the visible image or the active layer

### Installing Photoshop plug-ins (Windows)

Choose **Plugins > Open Plug-ins Folder**, copy your `.8bf` files and their supporting
files into it, then choose **Plugins > Rescan Plug-in Folders**. Both 32-bit and 64-bit
filters appear under **Plugins > Legacy Photoshop Plug-ins**.

Filters run on the active pixel layer, respect the selection, and apply as one undoable
step. A separate helper isolates plug-in crashes. Plug-ins still run with your user
permissions, so install only ones you trust. KPT and other formerly full-screen filters
get a bounded, movable window. [Plug-in details](plugins.md).

## Current Status

Patchy does not cover the full PSD surface yet, but a Photoshop round-trip mostly works with RGB/RGBA documents (8, 16, or 32 bits per channel) that use basic pixel layers, text objects, groups, masks, blend modes, layer styles, and supported adjustment layers.

Photoshop features not supported yet, or only partly:

- Editable Smart Filters cover many classic filters and Image > Adjustments commands with paintable shared masks and per-filter opacity and blend modes. In 8-bit and 16-bit RGB Photoshop files, the shared mask blends the original and filtered pixels on open and stays editable on save for supported stacks. Exporting an integer Smart Filter stack at 32 bits saves its displayed layer as a raster. Unsupported filter types, including Blur Gallery and Liquify, retain their saved previews and native records.
- **Vibrance** has Photoshop's **Temperature** and **Tint** sliders (a white balance on the finished picture, read from and saved to the same PSD layer), a **White Balance** eyedropper that sets them from a color in the image that should be neutral, and a **Use Legacy** box that picks between Photoshop's older Vibrance and Saturation and the newer one Photoshop 27 uses for its **Color and Vibrance** layers, both applied. **Clarity and Dehaze** and **Grain** adjustments open as preserved placeholders that name their kind and settings, without applying their effect
- True CMYK and Lab editing, CMYK saves of edited PSD files, editable spot separations and RGB component channels, multi-channel overlays, and full color-management parity (Patchy edits in RGB and converts the other modes on open; for print output see [Color and print](#color-and-print))
- OpenEXR imports single-part scanline or tiled RGB/RGBA or luminance images with supported compression; multipart, deep, and some compression types are unsupported. AVIF is desktop-only and exports still images, although sequences can be imported
- 16 and 32-bit gaps: filters without a deep version run on an 8-bit copy at 16 bits (unchanged pixels keep full precision) and are disabled at 32 bits, as are Liquify and the Filter Gallery; Smart Object contents and their Smart Filters render at 8 bits; Spot Healing, Remove Object, and Patch heal at 8-bit precision. Duplicate to New Layer copies a Remove Object variation at the source layer's native depth
- Layer comps, timeline/video editing, generative fill and expand inside a selection (animated GIF, WebP and PNG are supported; OpenAI Image Tools via API Key makes new layers from a prompt)
- Photoshop's own automation surfaces: Actions (.atn), UXP/JSX panels, and scripts written for Photoshop (Patchy has its own JavaScript scripting and batch processing)
- High-fidelity PSD/PSB edge cases and byte-perfect preservation of every Photoshop-only metadata block
- Performance: Patchy is slower than Photoshop, especially on large documents, and has no GPU acceleration (layer styles are not rendered in pixel shaders, for example). Rendering only on the CPU helps porting, keeps output the same on every platform, and adds stability, so it is a deliberate trade-off for now. Canvas compositing and image flattening are multithreaded, splitting large images (4 Mpx and up) into strips rendered on all CPU cores
