# Opening large PSD and PSB files

Split from [performance.md](performance.md) (GitHub #876): where the time of a File > Open goes, how the reader shares the work between threads, the rules that keep the result independent of the thread count, and how to measure it. What a damaged file may do to the reader is in [psd-reader-hardening.md](psd-reader-hardening.md).

## What runs where

`DocumentIo::read` stays one serial walk over the file. These parts run on workers:

- **Layer planes** (`LayerPlaneDecoder`, `src/psd/psd_layer_planes.hpp`). The constructor walks every record's channels on the calling thread, in file order: compression, payload spans, the mask rectangles and every decode-budget check, so whatever refuses a file does it before a buffer exists. Workers then unpack and interleave. `take(i)` hands out record `i`'s planes in order, and the caller decodes too while it waits, so the records' other blocks (styles, text, vectors) are parsed while later layers decode.
- **One big plane** (`for_each_decode_strip`, `psd_channel_data.cpp`): the flat composite and saved channels unpack RLE rows, interleave and convert CMYK, Lab, gray and 16-bit samples in row strips.
- **Shape layers and vector masks** (`finalize_vector_layers`, `psd_vector.cpp`): each layer's raster or effect silhouette is drawn on its own, several at once.

Text, descriptors, styles, Smart Objects and patterns are parsed on the calling thread. They are a small part of any file measured, and text reads DirectWrite.

## Rules

- **The document is the same whatever the thread count.** Tasks write only rows of their own; damaged rows are counted per layer; `take` rethrows a record's failure when that record is reached, and `finalize_vector_layers` the first layer's, so the error is the one a single thread stops at. `ReadOptions::decode_workers` sets the count for a test. Pinned by `psd_parallel_read_*` (every color mode, depth and compression, PSD and PSB, damaged rows, cut-short layer data, random damage, vector layers), which compare `tests/psd_load_digest.hpp` digests: extend the digest when a read produces something new.
- **No exception leaves a worker.** It is kept with its layer. Only a `std::runtime_error` from an inflate means a damaged channel; `std::bad_alloc` goes to the caller.
- **Memory in flight is bounded.** RLE and raw rows go straight into the layer's own buffers. Only zip channels need a whole inflated plane first, at most 256 MB of them at once (64 MB with a 32-bit `size_t`), and the vector layers being drawn together stay under an estimated 256 MB.
- **Buffers are detached once, on one thread**, before the row tasks start; tasks get raw row pointers. The per-sample `PixelBuffer::pixel()` this replaced checked the copy-on-write count for every sample, and that check, not the unpacking, was most of the old reader's time.
- **Worker counts come from `psd_decode_workers(bytes)`**: one thread below 2 MB of planes, else the machine's, at most 16, clamped to the idle pthread pool on the wasm main thread. A thread that cannot start leaves its work to the others.
- ICC transforms are created with `cmsFLAGS_NOCACHE`, so workers share one.

## Things a read does once

- `ScopedPhotoshopFontNames`: a font name resolves once per read. Each DirectWrite lookup walks the installed families, and a file names the same few fonts in every text layer.
- `gradient_fill_effect_coverage` (`vector_raster.cpp`): a shape that keeps Photoshop's pixels needs its effect silhouette only where the fill is not opaque. A gradient's silhouette is its coverage, so an opaque gradient is not drawn at all and a fading one only until the first pixel that shows it fades. Pinned against the drawn gradient by `vector_effect_matte_from_coverage_matches_the_drawn_gradient`.

## The first picture

The first frame of a canvas of 4 Mpx and more is composited in strips ([performance.md](performance.md#parallel-strip-rendering)), and every layer effect needs a mask over its whole layer first. The first strip to ask computes it while the others wait on its latch (`StyleMaskProvider`), so a poster with dozens of styled layers used one core for most of that frame.

- **A mask's own passes split by lines** (`src/core/line_chunks.hpp`, `layer_style_mask_ops.cpp`, `layer_alpha_mask`): the matte, dilation, tent and box blurs, contours, distance fields, height fields and stroke bands. Each line or value reads only input the pass does not write, so the floats are those of one thread; `style_mask_passes_split_across_threads_match_one_thread` compares every kind bit for bit. A pass that reads its neighbours writes to its own plane (`apply_effect_contour`) or splits along the other axis (`apply_bevel_contour_to_height_mask`).
- **Only for a mask others wait on.** `style_mask_for_render` opens a `WholePlaneScope` around a full-domain mask it is about to cache; outside one the helpers run inline, because a strip computing its own window has fifteen busy neighbours. On wasm the scope does nothing: the strips hold the thread pool.
- Still on one thread: the chamfer distance and the component flood fill (`chamfer_distance_and_strengths`, `layer_style_source_strengths`), which walk the plane in scan order.
- Not done: computing several layers' masks at once, ahead of the strips. A Center stroke or a bevel over an 11 Mpx layer works with about 530 MB, so within a sane memory limit only one runs at a time and the gain was 5%.

## The Layers panel

Every layer gets its row widgets while the file opens, so a file of thousands of layers spends most of its open there: [layer-panel-rebuilds.md](layer-panel-rebuilds.md).

## Measuring

`patchy_perf_tests psdopen <file ...>` (`tests/perf_psd_open.cpp` lists its environment variables) prints the reader's median, fastest and slowest run, the peak memory of a read, a digest of the loaded document, and the time of File > Open in a MainWindow until the call returns and until the first finished frame. `PATCHY_PERF_PSD_COMPOSITE=1` times the first picture alone and digests it, `PATCHY_PERF_SAMPLER=1` adds a profile of all threads, and `PATCHY_PERF_PSD_DIGESTS=<dir>` digests every PSD and PSB below a folder so two builds can be compared file by file. The digest of an untagged gray file differs from process to process: the assumed gray profile carries its creation time.

Medians on an i7-12700KF (20 threads), `opt-dev`, five reader and three open runs, before and after #876:

| File | Read | Peak memory of the read | Open to first frame |
|---|---|---|---|
| 8-bit RGB poster, 4961 x 3508, 39 layers, 103 MB | 6.8 s, 0.26 s | 680 MB, 595 MB | 8.3 s, 1.0 s |
| 8-bit RGB poster, 4000 x 2781, 50 layers with many effects, 152 MB | 9.0 s, 0.29 s | 926 MB, 851 MB | 20.5 s, 9.0 s |
| 8-bit RGB template, 415 layers, 355 MB | 21.3 s, 1.1 s | 2674 MB, 2330 MB | 25.6 s, 2.1 s |
| CMYK menu, 52 layers, 34 MB | 1.7 s, 0.64 s | 291 MB, 271 MB | 2.8 s, 1.4 s |
| The first poster at 16 bits, 132 MB | 11.2 s, 3.7 s | 1084 MB, 1079 MB | 13.8 s, 5.1 s |
| 2056 small layers, 9 MB | 2.6 s, 1.4 s | 360 MB, 363 MB | 9.7 s, 6.6 s |

What is left, by size: the effect masks and the strips of a poster full of layer effects, the rows of a file with thousands of layers, and the 16-bit gradient shapes, which the reader draws itself instead of keeping Photoshop's pixels.
