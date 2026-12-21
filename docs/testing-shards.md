# Testing: the sharded UI suite

Part of [testing.md](testing.md). Read before running the UI suite in parallel or changing `scripts\run-ui-suite-sharded.ps1` or `tests\ui\shard-rules.txt`.

## Status

`scripts\run-ui-suite-sharded.ps1` runs the whole UI suite as several processes at once, for development: on the 32-thread dev box the default 12 shards take about 8 minutes where the serial suite takes about 52. Releases do not use it. A release runs both suites in full, in one ordered process each ([testing.md](testing.md#running-and-filtering)), and `scripts\release\verify-windows.ps1` and the remote runners stay serial.

## Running it

From the repository root, in PowerShell 7, with nothing else running a UI suite:

```powershell
$env:PATCHY_LOCAL_FIXTURES_DIR = 'D:\path\to\main-checkout\local-test-fixtures'   # in a worktree
pwsh -NoProfile -File scripts\run-ui-suite-sharded.ps1
```

| Parameter | Default | Meaning |
|---|---|---|
| `-BuildDir` | `build\opt-dev` | the folder holding `patchy_ui_visual_tests.exe` |
| `-Shards` | 3 per 8 hardware threads, 2 to 12 | contiguous shards (lanes and the tail come on top); 8 leaves the box more room for other work |
| `-Filter` | none | the suite's comma-separated substring filter, applied before sharding |
| `-TimeScale` | 2 | `PATCHY_TEST_TIME_SCALE` for every process (the legacy budgets see a loaded machine) |
| `-WeightsFile` | automatic | a timings TSV to weigh the tests with |
| `-PlanOnly` | | write the plan and every `names.txt` without running |

It refuses to start while any `patchy_ui_visual_tests.exe` runs. It prints each process's progress once a minute, then every `[FAIL]` and `[CRASH]` line tagged with its folder, a `[SUMMARY]` line in the suite's own format (totals of every process, wall time of the whole run), and an untagged `  sharded:` line. Exit 0 when nothing failed (skips allowed); 1 when a test failed, a process died, timed out, ran a different number of tests than its list, or ended without a `[SUMMARY]` line (each named with its rerun command), or when the executed total differs from `--list`; 2 when it could not start.

## How it splits the suite

Every per-run root of the suite derives from the working directory: `test-artifacts` and the QSettings store under it, recovery, user scripts, assets, Recent thumbnails, adjustment presets and the font store (tests/ui/main.cpp), and the timings and skipped records (tests/test_harness.hpp). Each process therefore runs in its own folder under `<BuildDir>\s`, with `PATCHY_UI_TEST_FILTER`, `PATCHY_UI_TEST_PLATFORM` and every folder override (`PATCHY_SETTINGS_DIR`, `PATCHY_RECOVERY_DIR`, `PATCHY_USER_SCRIPTS_DIR`, `PATCHY_ASSETS_DIR`, `PATCHY_RECENT_THUMBNAILS_DIR`, `PATCHY_ADJUSTMENT_PRESETS_DIR`, `PATCHY_USER_FONTS_DIR`, `PATCHY_THEMES_DIR`) removed from its environment, `QT_QPA_PLATFORM=offscreen`, and its own `PATCHY_SINGLE_INSTANCE_NAME` and `PATCHY_MCP_ENDPOINT` (the suite never listens on the default names, its tests pick unique ones, but a `patchy.exe` a test starts would derive them from the user). Everything else, `PATCHY_LOCAL_FIXTURES_DIR` and `PATCHY_TEST_TIMEOUT_SECONDS` included, is inherited.

- Names come from `--list` (with `-Filter`), run in `s\list` because the suite's startup writes its working folder.
- Weights: the first of `-WeightsFile`, `<BuildDir>\shards-timings.tsv` (this script's last full merged timings) and `<BuildDir>\test-artifacts\timings-patchy_ui_visual_tests.tsv` (a serial run's) that knows at least half the selection; a test it does not know weighs the median. With none, every test weighs the same.
- `tests\ui\shard-rules.txt` takes tests out (below). What is left is cut into contiguous ranges of the registration order where the running weight crosses each k/N of the total. The plan is a pure function of the ordered names, the weights, the rules and N.
- Folders: `s\01` .. `s\NN`, one per `together` lane (`s\qt`), `s\tail`. Each holds `names.txt` (its exact selection, in order), `shard.log` (stdout and stderr) and its own `test-artifacts`. `s\plan.tsv` lists every test with its folder and weight.
- Each process starts through `scripts\run-throttled.bat` with `--filter-file names.txt`. The tail starts once every other process has ended.
- Before starting, the script stages the Filter Foundry plug-ins beside the binary itself (`require_filter_foundry_fixtures` copies them on first use, and several shards doing that at once would race), and hard-links the staged models of `<BuildDir>\ai-models-download` into each folder (the OCR, watermark and selection model tests read `<working folder>\ai-models-download`; without them those tests skip). A hard link, not a junction: deleting a shard folder then never reaches the build's files.

Folder names are short on purpose. Every artifact path grows by them, and the suite's paths reach 157 characters below the working folder, so a working folder may be at most 101 characters ([testing.md](testing.md#working-folder-depth)): the build folder at most 96 for `s\NN` and 94 for `s\tail` and `s\list`. With `test-shards\shard-NN` (21 characters) the atomic-write temporary of `ui_pdf_export_writes_unicode_paths` reached 263, and seven Unicode tests failed or timed out on a "Could not open ... for writing" box. `s\NN` adds 5. Before touching anything, `-PlanOnly` included, the script asks the binary for its numbers (`--path-headroom`) and checks its deepest folder (`s\` plus the longest of `NN`, `list`, `tail` and the lane names) against them; a folder too deep stops it with a `[FAIL] sharded run: shard folders too deep` message in the runners' format and exit 2 ([testing.md](testing.md#working-folder-depth)).

Each run deletes the previous `<BuildDir>\s` first, after checking that the repository root holds `CMakeLists.txt`, the build folder holds the suite and the target is its literal `s` child; the delete removes links (a test's directory symlink) without following them.

## Rerunning one folder

Every failure line names its folder. To rerun one exactly, in the state its first run left:

```bat
cd /d build\opt-dev\s\03 && ..\..\..\..\scripts\run-throttled.bat ..\..\patchy_ui_visual_tests.exe --filter-file names.txt
```

(`QT_QPA_PLATFORM=offscreen` and `PATCHY_LOCAL_FIXTURES_DIR` as for the run.) The script prints the same command with absolute paths. A rerun in that folder keeps the artifacts and settings its first run left, as a second serial run would.

## The rules file

`tests\ui\shard-rules.txt`, one rule per line, `#` comments; a pattern is a whole name or a PowerShell wildcard, and a test may match one rule only. Without `-Filter` a rule that matches no test stops the run, so a renamed test cannot drop its rule silently. Every rule carries a comment naming its dependency.

- `together <lane> <pattern>`: the lane's tests run in one extra process beside the shards, in registration order. The `qt` lane holds the 16 tests that turn on `QStandardPaths` test mode: they write the per-user `qttest` folders, which every process shares and which cannot be redirected on Windows. A new test that turns on test mode joins the lane.
- `tail <pattern>`: runs after everything else, serially, in `s\tail`, whose `test-artifacts` first gets the build folder's own top-level files and then every shard's. `visual_contact_sheet_contains_new_feature_artifacts` is the one tail test: it reads PNGs written across the suite and the core suite's `filter_*.bmp`, `tool_*.bmp` and `document_*.bmp` pictures, which only `<BuildDir>\test-artifacts` holds (a serial run reads them there too).

Font registrations are permanent process state ([testing-offscreen.md](testing-offscreen.md)), so a shard that starts mid-suite lacks the faces earlier tests registered. In the runs so far no test needed them: the text raster pins passed in every shard, and `missing_font_type_tests` stays last in the last shard. A dependency of that kind would get a rule of its own; never edit or skip a test to fit the split.

## Merged outputs

In `<BuildDir>\s`:

- `timings-patchy_ui_visual_tests.tsv`: every process's rows, slowest first, with a fourth `shard` column. A full run also copies it to `<BuildDir>\shards-timings.tsv`, the next run's weights.
- `skipped-patchy_ui_visual_tests.txt`: every skip, sorted by name, in the suite's record format.

Times under load run about 1.3 to 1.5 times the serial ones, so the summed process time exceeds a serial run's.

## Measured (dev box, 32 threads, opt-dev, November 2026)

Full runs of 3,889 tests after the fixes above, each matching the serial run's pass and skip sets (16 skips, the same names):

| Shards | Wall time | Summed process time | Failed |
|---|---|---|---|
| serial | 3,141 s | 3,141 s | 1 (`ui_start_panel_recent_grid_stores_the_opened_documents_picture`, a known race) |
| 6 | 711 s | 3,994 s | 0 |
| 8 | 616 s, 551 s | 4,648 s, 4,189 s | 0, 1 |
| 12 | 501 s, 461 s | 5,694 s, 5,161 s | 0, 0 |
| 16 | 411 s | 6,043 s | 0 |

The single biggest tests set the floor: under load `ui_shape_appearance_fields_show_on_the_canvas_for_every_shape_kind` takes about 130 s and each `ui_text_size_sweep_keeps_text_fitting_*` 75 to 90 s.

Failed under load: `ui_airbrush_fast_strokes_ignore_mouse_event_density`, once in seven runs (8 shards), the timer-driven stroke case in [testing.md](testing.md#failure-and-lifetime-traps). `ui_recent_thumbnails_network_files_are_pictured_in_the_background` missed its 8 s wait once (December 2026, 6 shards on a 20-thread host beside a large git fetch; the thumbnail worker is a low-priority thread) and passed alone and in the same order on the idle host. Investigate any other failure like a full-suite failure ([testing.md](testing.md#driving-dialogs)).