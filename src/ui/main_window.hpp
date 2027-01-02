#pragma once

#include "color/color_management.hpp"
#include "core/text_path.hpp"
#include "core/adjustment_layer.hpp"
#include "core/background_eraser.hpp"
#include "core/brush_dynamics.hpp"
#include "core/channel_view.hpp"
#include "core/color_replace.hpp"
#include "core/document.hpp"
#include "core/document_recovery_store.hpp"
#include "core/hdr_color.hpp"
#include "ui/document_session_store.hpp"
#include "core/layer_alignment.hpp"
#include "core/selection_brush.hpp"
#include "core/layer_metadata.hpp"
#include "core/layer_tree.hpp"
#include "core/resample.hpp"
#include "core/smart_filter.hpp"
#include "core/text_warp.hpp"
#include "core/trustmark_payload.hpp"
#include "filters/filter_registry.hpp"
#include "formats/format_registry.hpp"
#include "plugins/legacy_photoshop_adapter.hpp"
#include "plugins/plugin_host.hpp"
#include "ui/canvas_types.hpp"
#include "ui/channel_panel.hpp"
#include "ui/hotkey_registry.hpp"
#include "ui/image_save_options.hpp"
#include "ui/image_tools_provider.hpp"
#include "ui/watermark_settings.hpp"
#include "ui/layer_style_dialog.hpp"
#include "ui/layer_row_options.hpp"
#include "ui/layer_thumbnail_size.hpp"
#include "ui/multipage_pdf_export_dialog.hpp"
#include "ui/preferences_themes_page.hpp"
#include "ui/script_stroke.hpp"
#include "ui/opacity_value.hpp"
#include "ui/painted_pixel_outline.hpp"
#include "ui/quick_mask_options.hpp"
#include "ui/view_extras.hpp"
#include "ui/wheel_input.hpp"
#include "ui/stress_test.hpp"
#include "ui/text_find_replace.hpp"
#include "ui/text_fit_lines.hpp"
#include "ui/text_paragraph_metrics.hpp"
#include "ui/tool_palette_customization.hpp"
#include "ui/tool_palette_position.hpp"
#include "ui/unit_spin_box.hpp"
#include "ui/update_installer.hpp"

#include <QBrush>
#include <QByteArray>
#include <QColor>
#include <QElapsedTimer>
#include <QHash>
#include <QImage>
#include <QMargins>
#include <QSize>
#include <QKeySequence>
#include <QMainWindow>
#include <QPageLayout>
#include <QPixmap>
#include <QPersistentModelIndex>
#include <QPoint>
#include <QPointer>
#include <QRect>
#include <QRegion>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QTransform>
#include <span>
#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <initializer_list>
#include <memory>
#include <optional>
#include <set>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

class QAbstractButton;
class QButtonGroup;
class QAction;
class QActionGroup;
class QCheckBox;
class QCloseEvent;
class QComboBox;
class QDialog;
class QListWidget;
class QListWidgetItem;
class QDockWidget;
class QDoubleSpinBox;
class QDragEnterEvent;
class QDragMoveEvent;
class QDropEvent;
class QEvent;
class QFontComboBox;
class QFrame;
class QImage;
class QKeyEvent;
class QLabel;
class QLayout;
class QLineEdit;
class QMenu;
class QMimeData;
class QProgressDialog;
class QPushButton;
namespace patchy::ui::openai {
struct GifFrame;  // openai_images.hpp: a decoded animation frame and its delay
}  // namespace patchy::ui::openai

namespace patchy::ui {
struct PdfImportDialogStart;  // pdf_import.hpp
struct CmykProofOpenNotice;   // main_window_files.cpp: what the CMYK Proof open notice says

class SaveProgress;
class FindReplaceTextDialog;  // find_replace_text_dialog.hpp
class DocumentPathLabel;
struct NewLayerSettings;
struct WebExportOpening;
class ColorWellSwatch;
class PanelColumn;
struct PanelSpec;
class AssetLibrary;
class AssetsPanel;
class GlyphsPanel;
struct GlyphCell;
struct SelectedLetter;
class ToolPaletteFooter;
class ToolPaletteLayout;
class ArtboardPresetPicker;
struct StrokeStylePreset;
struct ShapePixelOptions;
enum class LayerCtrlClickTarget;
enum class TextEditKey : std::uint8_t;  // text_edit_keys.hpp
// Text recognition (ocr_recognition.hpp, ocr_text_layers.hpp).
struct OcrLayerOptions;
struct OcrLayerStyle;
struct OcrRecognitionOutcome;
struct OcrRecognitionRequest;
struct OcrSourceImage;
struct RecognizeTextChoice;         // recognize_text_dialog.hpp
struct FindMatchingFontChoice;      // find_matching_font_dialog.hpp
struct RecognizeTextDialogContext;
enum class OcrLayerMode;
}  // namespace patchy::ui
namespace patchy::ocr {
class Cancel;   // ocr/ocr_engine.hpp
struct Result;
}  // namespace patchy::ocr
class QShowEvent;
class QSlider;
class QSplitter;
class QSpinBox;
class QVBoxLayout;
class QTabWidget;
class QTextBlockFormat;
class QTextCharFormat;
class QTextDocument;
class QTextEdit;
class QToolBar;
class QIcon;
class QToolButton;
class QTimer;
class QFileSystemWatcher;

namespace patchy {
struct BrushTip;
class CmykProofTransform;
class CmykWorkingSpace;
struct ImageTraceResult;
struct LiveShapeParams;
struct PathSubpath;
struct VectorFill;
struct VectorPath;
struct VectorShapeContent;
}

namespace patchy {
struct LayerDropRequest;
}  // namespace patchy

namespace patchy::ai {
struct AiMask;
class InferenceCancel;
}

namespace patchy::ui {

struct PdfImportedDocument;
struct PdfImportedImage;  // pdf_image_import.hpp
enum class PdfImportColorMode;
enum class PdfPagesMerge;
struct ScriptScan;
struct ShapeAppearanceSettings;
class ShapeAppearancePanel;
struct ShapeAppearanceTarget;
struct ShapeAppearanceLiveRun;

namespace user_fonts {
struct AddFontsResult;
}

struct HueSaturationSettings;
// Same aliases as filter_workflows.hpp (an alias cannot be forward-declared);
// identical redeclaration is legal and compiler-checked.
using LevelsSettings = LevelsAdjustment;
using ColorBalanceSettings = ColorBalanceAdjustment;
using PosterizeSettings = PosterizeAdjustment;
using ThresholdSettings = ThresholdAdjustment;
using ExposureSettings = ExposureAdjustment;
using ChannelMixerSettings = ChannelMixerAdjustment;
using PhotoFilterSettings = PhotoFilterAdjustment;
using GradientMapSettings = GradientMapAdjustment;
using BlackWhiteSettings = BlackWhiteAdjustment;
using ColorLookupSettings = ColorLookupAdjustment;
using SelectiveColorSettings = SelectiveColorAdjustment;
using VibranceSettings = VibranceAdjustment;
using GrainSettings = GrainAdjustment;
using ClaritySettings = ClarityAdjustment;
using BrightnessContrastSettings = BrightnessContrastAdjustment;
struct ScannerAcquireResult;
struct UpdateInfo;
enum class DividePhotosExistingFiles : int;
enum class ExportDocumentsExistingFiles : int;
struct ImageSequenceNaming;
// create_actions() build-phase context (main_window_actions_internal.hpp).
struct ActionBuildContext;
class BrushDynamicsButton;
class CanvasBrushPanel;
class OpacitySpinBox;
class TextKerningSpinBox;
class OptionsFlowContainer;
class BrushTipLibrary;
class BrushAutomationLibrary;
class BrushTipPicker;
class DocumentFloatWindow;
class DocumentRecoveryCoordinator;
class RecoveryInstanceFolder;
struct OrphanedRecoveryFolder;
class CustomShapeLibrary;
class AnimationPreviewWindow;
class PalettePanel;
class ColorDockPanel;
class CloneSourcePanel;
class PathsPanel;
struct PathCommandRefusals;
class StartPanel;
class ThemeEffectsOverlay;
class PatternLibrary;
struct StartupLibraryPreloads;
class GradientLibrary;
struct GradientLibraryEntry;
class ScriptEngineHost;
struct GeglFilterScanResult;
struct FilterDialogSpec;
class ScriptEditorDialog;
class StyleLibrary;
class ContourLibrary;
class StatusDocumentInfoLabel;
class StatusSelectionInfoLabel;
class ZoomPercentEdit;
class ZoomStatusBar;

// A QAction property marking a menu command that works with no document open
// (recent-file rows, panel toggles); see command_works_without_document.
inline constexpr char kWorksWithoutDocumentProperty[] = "patchy.worksWithoutDocument";
// Help > Patchy Help (F1, GitHub issue 584) opens the feature list in the browser.
inline constexpr char kPatchyHelpUrl[] = "https://github.com/SethRobinson/Patchy/blob/main/docs/features.md";
inline constexpr char kHelpUrlProperty[] = "patchy.helpUrl";
// Preferences > Colors and Themes > How to Make a Theme opens the guide for theme authors.
// Released builds keep opening this address, so the page never moves.
inline constexpr char kPatchyThemeGuideUrl[] =
    "https://github.com/SethRobinson/Patchy/blob/main/docs/making-themes.md";
// Whether a menu-bar command stays enabled on the empty workspace (GitHub issue
// 162). Every other menu-bar command is a document action, disabled until a
// document is open; `command_id` is its hotkey id or empty.
[[nodiscard]] bool command_works_without_document(const QAction& action, const QString& command_id);

struct GmicRenderResult;  // main_window_gmic.cpp
struct GmicRunInput;

class MainWindow final : public QMainWindow {
  friend class MainWindowSaveHost;
  Q_OBJECT

  // The open-document record lives in ui/document_session.hpp; the alias keeps the
  // MainWindow::DocumentSession spelling every TU and friend uses. It stays private and above
  // every use: GCC rejects a class that uses a name and then redeclares it (-Wchanges-meaning,
  // an error in the AppImage's GCC 12), which MSVC and clang accept.
  using DocumentSession = patchy::ui::DocumentSession;

public:
  // What a layer export writes (#462): the layer as composited, or its layer mask or vector
  // mask as a canvas-size grayscale image (the mask thumbnails' Export submenus).
  enum class LayerExportSource { Layer, LayerMask, VectorMask };
  // Legacy plug-ins: true from the moment a folder scan is scheduled until its
  // result is applied (tests and Preferences wait on it; docs/plugins.md).
  [[nodiscard]] bool legacy_plugin_scan_in_flight() const noexcept;
  // One character format's family (the render families plus the display family the commit
  // reads), for callers typing runs in several families into one session.
  void apply_text_family_to_format(QTextCharFormat& format, const QString& family) const;
  explicit MainWindow(QWidget* parent = nullptr);
  ~MainWindow() override;
  // Customize Tool Palette (GitHub issues 213, 316 and 199; docs/tool-palette.md): opens the
  // dialog (non-modal; a second call brings the open one forward on that tab), and applies and
  // stores a choice live. `parent` is the dialog it opens from (Preferences), else the window.
  void show_tool_palette_customization(ToolPaletteCustomizeTab tab = ToolPaletteCustomizeTab::Tools,
                                       QWidget* parent = nullptr);
  void apply_tool_palette_customization(const ToolPaletteCustomization& customization);
  [[nodiscard]] const ToolPaletteCustomization& tool_palette_customization() const noexcept {
    return tool_palette_customization_;
  }
  [[nodiscard]] ToolPaletteLayout* tool_palette_layout() const noexcept { return tool_palette_layout_; }
  // Where the tool palette sits (GitHub issue 865; docs/tool-palette-position.md): Window >
  // Tool Palette Layout, the Customize Tool Palette dialog, the grip drag, patchy.ui.toolPalette.position. Moving it closes an
  // open overflow expansion and keeps a hidden palette hidden; the layout record saves it.
  [[nodiscard]] ToolPalettePosition tool_palette_position() const noexcept { return tool_palette_position_; }
  void set_tool_palette_position(ToolPalettePosition position);
  // The spot the palette takes at a position, in window coordinates (its collapsed width, the
  // central area's height), and the spot nearest a window point: the grip drag's drop target.
  [[nodiscard]] QRect tool_palette_spot_rect(ToolPalettePosition position) const;
  [[nodiscard]] ToolPalettePosition nearest_tool_palette_position(const QPoint& window_position) const;
  // Preferences' toolbar icon size and tool group opening (GitHub issues 213 and 459), which
  // Preferences and the customize dialog both show: stores a changed value, applies both
  // live, and moves the controls of an open Preferences or customize dialog to match.
  void apply_tool_palette_preferences(ToolbarIconSize icon_size, ToolFlyoutOpenMode flyout_open_mode);
  [[nodiscard]] ToolFlyoutOpenMode tool_flyout_open_mode() const noexcept { return tool_flyout_open_mode_; }
  // Preferences' "Use Shift for tool switch" (GitHub issue 628): stores a change and applies
  // it at once. Off, a tool group's plain letter walks the group as Shift+letter does.
  void set_use_shift_for_tool_switch(bool use_shift);
  [[nodiscard]] bool use_shift_for_tool_switch() const noexcept { return use_shift_for_tool_switch_; }
  // True where Patchy draws its own window frame (Windows, and Linux unless the
  // "Use the system title bar" preference is on): the frameless flag, the chrome buttons
  // in the menu-bar row, and the edge-resize machinery. macOS uses the native frame and
  // global menu bar (docs/platform.md). On Linux the preference is read once, on the
  // first call, so a change applies on the next launch.
  [[nodiscard]] static bool use_custom_window_chrome();
  // Linux: true where Qt exports the menu bar to the desktop's global menu (KDE's Global
  // Menu, elementary, Unity-style panels). Probed once; false elsewhere.
  [[nodiscard]] static bool desktop_has_global_menu_bar();
  // Whether "Use the system title bar" is in effect: the stored choice, else the desktop
  // default (on with a global menu bar). Inert off Linux.
  [[nodiscard]] static bool system_title_bar_effective();
  // A plain mouse wheel zooms by default on every platform (Seth, October 2026). macOS
  // used to default this off for trackpads, which no longer read the setting: a
  // two-finger scroll always pans and pinch zooms (docs/view-navigation.md).
  static constexpr bool kWheelZoomsDefault = true;
  // initial_history_label names the new session's first history state ("Open",
  // an import label, ...); empty means a generic "New document".
  // Background adds the session and its tab without making it the active document: no
  // panel rebuild, no composite, no tab switch. For the pages of a multi-page import
  // after the first, where activating 84 documents only to land back on page 1 was pure
  // cost. The session fits its view the first time it IS activated.
  enum class SessionActivation { Activate, Background };
  // `before_activation` runs on the new session once its history is initialized and before
  // its tab exists and its panels are built: Duplicate Document hands over the copied
  // history and panel state there, so the rows are built once, from the final state.
  void add_document_session(Document document, QString title, QString path = {},
                            QString initial_history_label = {},
                            SessionActivation activation = SessionActivation::Activate,
                            const std::function<void(DocumentSession&)>& before_activation = {});
  // The opening view for a session just added outside the open paths (recovery, Edit
  // Contents, documents made from history, layers or patterns): fitted when larger than the
  // view, 100% otherwise (GitHub issue 247), again once the event loop has laid the page out.
  void apply_opening_view(DocumentSession& target_session);
  // Command-line, forwarded and macOS open-event files: documents and folders open, and each
  // .patchyscript then opens the script install dialog (install_script_from_file), in order.
  void open_command_line_files(const QStringList& paths);
  // Bring this already-running window to the foreground and open the files a second launch handed off
  // via the single-instance channel (see src/app/main.cpp).
  void activate_for_second_instance(const QStringList& paths);
  // The foreground half of that, run the moment a relaunch's request arrives: un-minimize, raise
  // and activate the window, then the open modal dialog if there is one (file opens wait for the
  // dialog to close; the relaunch's foreground grant would not last that long).
  void bring_to_front_for_second_instance();
  // Save a PNG grab of this window — or a named child widget, optionally cropped to a
  // sub-rect of it — for external verification tooling (the `--screenshot` flag in
  // src/app/main.cpp). Returns false when the widget name is unknown or the save fails.
  bool save_debug_screenshot(const QString& file_path, const QString& widget_name = {},
                             const QRect& region = {});
  void show_update_available(const UpdateInfo& update);
  // After a one-click update (docs/auto-update.md): AI apps whose connector was running
  // during the update still use the previous version until they restart. `apps` are their
  // names as the installer found them ("Claude", "Codex").
  void show_connector_restart_notice(const QStringList& apps);
  // The startup update check (honors updates/checkOnStartup, the chosen interval and a
  // skipped version; docs/auto-update.md). Called from src/app/main.cpp
  // only, so tests constructing MainWindow never fire network requests; the result lands on
  // the start panel's status line and, for an available update, show_update_available.
  void begin_startup_update_check();
  // AppImage only (docs/appimage.md, "Applications menu entry", GitHub issue 226): refreshes
  // an entry Patchy added when the AppImage moved or a new release changed it, and otherwise
  // offers once to add one. Called from src/app/main.cpp only, never for headless, script or
  // screenshot runs, so tests see the offer only when they ask for it.
  void begin_appimage_menu_entry_startup();
  // Forced-exit path only (main.cpp, a worker still blocked after the bounded quit
  // wait): stops recovery writes and deletes the recovery folder now, since the
  // destructor that normally drops it will not run. See docs/document-recovery.md.
  void discard_recovery_folder_for_forced_exit();
  [[nodiscard]] const HotkeyRegistry& hotkey_registry() const noexcept { return hotkey_registry_; }
  // The one list both Edit > Presets and the Preferences Presets page read
  // (labels, order, groups, hotkey ids, and the open function).
  struct PresetManagerEntry {
    const char* text;                // QT_TR_NOOP, MainWindow context (menu and button)
    const char* description;         // QT_TR_NOOP, the Preferences page's line
    const char* action_object_name;  // the Edit > Presets QAction
    const char* button_object_name;  // the Preferences page button
    const char* hotkey_id;           // permanent
    void (MainWindow::*open)(QWidget* parent);
    bool separator_before;           // starts a new group
  };
  [[nodiscard]] static const std::vector<PresetManagerEntry>& preset_manager_entries();
  // Theme extras (main_window_theme_extras.cpp): the effects overlay over the document
  // area, the theme menu right of Help, and whether the empty start screen shows.
  [[nodiscard]] ThemeEffectsOverlay* theme_effects_overlay() const;
  [[nodiscard]] QMenu* theme_menu() const { return theme_menu_; }
  [[nodiscard]] bool start_screen_showing() const;
  [[nodiscard]] BrushTipLibrary& brush_tip_library();
  [[nodiscard]] BrushAutomationLibrary& brush_automation_library();
  void activate_automation_brush(const ScriptStroke& brush);
  void refresh_automation_brush_presets();
  // `parent` (Edit > Presets passes none, the Preferences Presets page itself)
  // owns the Saved Brushes dialog; null means the main window.
  void manage_automation_brush_presets(QWidget* parent = nullptr);
  void save_current_automation_brush();
  [[nodiscard]] PatternLibrary& pattern_library();
  [[nodiscard]] GradientLibrary& gradient_library();
  [[nodiscard]] StyleLibrary& style_library();
  [[nodiscard]] ContourLibrary& contour_library();
  void set_active_brush_tip(const QString& tip_id, bool announce, bool apply_tool_settings = true);
  void define_brush_tip_from_selection();
  [[nodiscard]] QImage capture_brush_tip_define_source() const;
  // Edit > Define New Preset > Define Pattern (GitHub issue 747): the visible composite of
  // the selection's bounding rectangle, or of the whole canvas, becomes a library pattern
  // under the name the prompt returns. The document is not changed.
  void define_pattern_from_document();
  // Profiling stress test, CLI entry (`patchy --stress-test=<preset>`): defers the
  // run until the event loop starts, writes the report, and exits the application
  // with 0 (success) or 1 (failure). See main_window_stress_test.cpp.
  void start_cli_stress_test(StressTestOptions options);
  // CLI export (`patchy <file> --export <out>`): defers until the event loop starts,
  // optionally appends a marker string to every text layer through real inline-editor
  // sessions (`--append-text`, re-rendering each layer's raster from its text data),
  // saves the document to the output path, and exits the application with 0 on
  // success or a nonzero code (2 = no document opened, 3 = save failed). See
  // main_window_files.cpp.
  void run_cli_export(const QString& output_path, const QString& append_text);
  // Automation runs (run_cli_export) must never block on a dialog: this suppresses
  // the interactive prompts on the open/edit/save paths (open-failure and import-note
  // boxes, indexed-palette adoption offer, missing-font substitution confirm, format
  // data-loss confirms). Set before opening files: with no document open yet the Type tool goes
  // back to the default font, so a script's text never depends on the font the user picked last.
  void set_cli_automation_mode(bool enabled);
  [[nodiscard]] bool unattended_automation() const;
  // Object Selection's High Quality model (EfficientViT-SAM XL0, docs/ai-selection-models.md):
  // a one-time download into the app-data folder (main_window_ai_selection.cpp). The offer
  // asks once, the first time the tool is chosen on a desktop build without the model
  // (never offscreen or unattended); choosing High Quality on the options bar asks again.
  // The download runs under a window-modal progress dialog with Cancel, or with status-bar
  // progress and `keep_alive` called while it waits when show_dialog is false (scripts).
  // Returns true once the model is present; `error` stays empty after a cancel. The progress
  // dialog is modal to `dialog_parent` (Preferences passes itself), else to the main window.
  bool download_high_quality_object_selection_model(bool show_dialog, const std::function<void()>& keep_alive,
                                                    QString* error, QWidget* dialog_parent = nullptr);
  // Preferences > Tools > Delete: frees the loaded sessions and deletes the downloaded High
  // Quality files by name (delete_downloaded_high_quality_model). Object Selection falls back
  // to Standard, and the Model choice and the first-use offer reset, so the tool offers the
  // download again.
  bool delete_high_quality_object_selection_model(QString* error);
  // The TrustMark watermark models (docs/watermarks.md, main_window_watermarks.cpp): one
  // optional download, only on request, with a window-modal progress dialog (modal to
  // `dialog_parent` when given) or status-bar progress when show_dialog is false (scripts).
  // True once the models are present; `error` stays empty after a cancel.
  bool download_watermark_models(bool show_dialog, const std::function<void()>& keep_alive, QString* error,
                                 QWidget* dialog_parent = nullptr);
  // Preferences > Tools > Delete: frees the sessions and deletes exactly the model files.
  bool delete_watermark_models(QString* error);
  // The text recognition models (docs/ocr-engines.md, "PP-OCR"): one optional download, only
  // when the user presses a Download button, with a progress dialog modal to `dialog_parent`
  // (this window when null). True once the models are present; `error` stays empty after a
  // cancel. Never called by a script or any unattended path.
  bool download_ocr_models(QString* error, QWidget* dialog_parent = nullptr);
  // Preferences > Tools > Delete: frees the sessions and deletes exactly the model files.
  bool delete_ocr_models(QString* error);
  // Image > Add Invisible Watermark: embeds a TrustMark payload (Q variant) into the active
  // 8-bit pixel layer as one undo step. False with a translated `error` when it cannot.
  bool apply_invisible_watermark(trustmark::Schema schema, const std::vector<std::uint8_t>& data_bits,
                                 float strength, QString* error);
#ifndef Q_OS_WASM
  // Automatic document recovery (docs/document-recovery.md, main_window_recovery.cpp):
  // a timer writes a PSB copy of every modified document into this instance's
  // recovery folder; a launch after a crash reopens what it finds. The web build has
  // no recovery store.
  // Re-reads the recovery preferences and restarts or stops the timer.
  void apply_recovery_preferences();
  // The timer tick, callable on demand: writes a recovery copy of every modified
  // document whose state changed since its last copy. Returns the PSB paths it
  // started writing; empty when the app is busy (a modal dialog, a canvas gesture,
  // a write still in flight) or nothing changed. `wait` pumps events until the
  // background write has finished, so the files exist when it returns.
  QStringList write_recovery_now(bool wait);
  [[nodiscard]] QString recovery_directory() const;
  // The recovery copies this instance holds right now.
  [[nodiscard]] std::vector<recovery::RecoveryEntry> list_recovery_entries() const;
  // Recovery folders left by instances that are no longer running.
  [[nodiscard]] std::vector<OrphanedRecoveryFolder> list_orphaned_recovery() const;
  // Reopens every orphaned recovery copy as a modified document titled
  // "<name> (Recovered)" (its path set to the original file when known) and moves
  // the copy into this instance's folder. Returns the new session ids. Files that
  // fail to open stay where they are and are reported in the status bar.
  std::vector<std::int64_t> recover_orphaned_documents();
  // Deletes every orphaned recovery folder; returns how many documents were dropped.
  int discard_orphaned_recovery();
#endif
  // The JS scripting engine (lazily created; see main_window_scripting.cpp and
  // docs/scripting.md).
  [[nodiscard]] ScriptEngineHost& script_engine_host();
  // Runs one G'MIC library filter (an id from the offered catalog, one value per
  // value-carrying parameter; missing values use the defaults) on the active layer:
  // limited to the selection, one undo step. `input_mode` names the layers it works on
  // ('.' active, '*' all, '+' active and below, '-' active and above, 'v' visible,
  // 'i' hidden); 0 uses the filter's own. Every chosen layer that may be changed is.
  // False when it was refused, failed or was cancelled. docs/gmic.md.
  bool apply_gmic_filter(const std::string& filter_id, const std::vector<std::string>& values,
                         char input_mode = 0);
  // The same run for a script: any open document's layer, no prompts, no status text and
  // no undo of its own (`before_write` runs just before the document changes, so the
  // caller can take its snapshot; the caller also refreshes). `show_progress` false waits
  // without a progress box. `error` gets the reason for Error; `added_layers` the count of
  // layers the filter added. `keep_running`, when given, is called several times a second
  // while the filter runs (a script feeds its inactivity watchdog there); false stops the run.
  enum class GmicApplyStatus { Applied, NoChange, Cancelled, Error };
  GmicApplyStatus apply_gmic_filter_to_layer(DocumentSession& session, CanvasWidget* canvas, LayerId layer_id,
                                             const std::string& filter_id, const std::vector<std::string>& values,
                                             char input_mode, bool show_progress,
                                             const std::function<void()>& before_write, QString* error,
                                             std::size_t* added_layers,
                                             const std::function<bool()>& keep_running = {});
  // Runs a script in THIS instance and appends console output, errors, and a
  // final "[done]"/"[failed]" line to output_path when the run fully completes
  // (a forwarded `--run-script` from a second launch lands here, like
  // save_debug_screenshot does for --screenshot). Empty output_path = no file.
  // script_args holds raw --script-arg "key=value" tokens (patchy.args).
  void run_script_command(const QString& script_path, const QString& output_path,
                          const QStringList& script_args = {});
  // CLI `--run-script` in a fresh unattended instance (`--export` pattern):
  // defers until the event loop starts, runs the script, writes the output
  // file, and exits 0 on success or 4 on script failure.
  void run_cli_script(const QString& script_path, const QString& output_path,
                      const QStringList& script_args = {});
  // Script folders (main_window_scripting.cpp): bundled scripts ship next to
  // the binary (Resources/ on macOS, share/patchy/ on Linux); user scripts
  // live under the per-user app-data folder (created on first use).
  [[nodiscard]] static QString bundled_scripts_directory();
  [[nodiscard]] static QString user_scripts_directory();
  // The built-in Color Lookup tables shipped beside the binary (docs/builtin-luts.md), or
  // empty where the build has none (the web build).
  [[nodiscard]] static QString bundled_luts_directory();
  // Every extension File > Open lists in this build (file_format_entries' open
  // extensions). The installers' "Open with" lists are checked against it.
  [[nodiscard]] static QStringList openable_file_extensions();
  // Keeps one persistent QAction per script in the scan (File > Scripts entries and the
  // hotkey commands of category "scripts", ids from script_hotkey_command_id): new scripts
  // register, vanished ones unregister, and every action's text, icon, path and @hotkey
  // default follow the files. The only sanctioned late hotkey registration; see
  // docs/scripting.md "Script hotkeys". Runs at construction, on every Scripts menu
  // rebuild, on every Script Manager tree refresh, and before the Hotkeys page is built.
  void refresh_script_commands(const ScriptScan& scan);
  // Scans the script folders, refreshes the commands, and rebuilds an open Script
  // Manager tree: what every path that changes the folders calls afterwards.
  ScriptScan rescan_scripts();
  // File > Scripts > Install Script from URL / from File (script_install.hpp,
  // docs/scripting-packages.md): the download or the picked file, the confirmation with
  // its risk box, the write, then a rescan so the menu lists the new scripts. An empty
  // `path` asks for a file; a dropped .patchyscript passes its path. Return the installed
  // path, empty when nothing was installed.
  QString install_script_from_url();
  QString install_script_from_file(const QString& path = QString());
  // Last opens the page the dialog was closed on (preferences/lastPage).
  enum class PreferencesPage { Last, Application, Hotkeys };
  // Preferences opened on the Hotkeys page with its search field prefilled (the Script
  // Manager's "Assign Hotkey..." passes the script's display name).
  void show_hotkey_preferences(const QString& search = QString()) { show_preferences(PreferencesPage::Hotkeys, search); }
  // Opens the bundled scripting guide (scripting-guide.md, shipped with the
  // scripts) in the markdown viewer; public so the Script Manager's Help
  // button shares the Help-menu instance.
  void open_scripting_guide();
  // Help > Set up AI Control: the paste-into-your-assistant dialog
  // (ai_setup_dialog.hpp), single non-modal instance like the guide.
  void open_ai_setup_dialog();
  // Plugins > Companions > OpenAI Image Tools (docs/openai-images.md) and Gemini Image Tools
  // (docs/gemini-images.md): one non-modal instance each. Not on wasm.
  void open_image_tools_dialog(ImageToolsProvider provider);
  // The functions below serve both dialogs; `provider` only names layers and undo steps.
  // The dialog's view of the window: the active document's canvas size (empty without one),
  // its session id (-1 without one), and reference images from the active layer (rendered
  // alone, cropped to its bounds) or from the visible composite. Null images set *error.
  [[nodiscard]] QSize openai_canvas_size() const;
  [[nodiscard]] std::int64_t openai_target_session_id() const;
  [[nodiscard]] QImage openai_reference_from_active_layer(QString* label, QString* error) const;
  [[nodiscard]] QImage openai_reference_from_visible_image(QString* error) const;
  // Adds each image as a new pixel layer above the selection in the document with
  // `session_id` (or, when that one has closed or there is none, a new document), named
  // from the prompt, as one undo step. `fit_to_canvas` scales each image to fit the
  // canvas; otherwise it keeps its pixel size. All are centered. Returns the layers added.
  int add_openai_generated_layers(std::int64_t session_id, const std::vector<QImage>& images, const QString& prompt,
                                  bool fit_to_canvas, LayerId* added_top = nullptr,
                                  ImageToolsProvider provider = ImageToolsProvider::OpenAi);
  // Edit and Remove: the active document's selection as a request source. `region` is the
  // context area (openai::context_region), `context` the visible image over it (RGBA8) and
  // `coverage` the selection over it (Grayscale8). With no selection, `whole_when_none` takes
  // the whole canvas (Edit), else it fails with *error (Remove); no document always fails.
  bool openai_masked_source(std::int64_t* session_id, QRect* region, QImage* context, QImage* coverage,
                            QString* error, bool whole_when_none = false) const;
  // Adds each region-sized image as a new pixel layer at `region` in the document with
  // `session_id`, masked by `coverage` when it is not null (otherwise the image's transparency
  // is the shape), as one undo step. Returns the layers added; 0 when that document has closed.
  int add_openai_masked_layers(std::int64_t session_id, const std::vector<QImage>& images, QRect region,
                               const QImage& coverage, const QString& name, double feather = 0.0,
                               LayerId* added_top = nullptr,
                               ImageToolsProvider provider = ImageToolsProvider::OpenAi);
  // Expand: the active document's visible image at full size, for the request frame. False
  // with *error without a document or when a geometry change is not possible now.
  bool openai_expand_source(std::int64_t* session_id, QSize* canvas, QImage* visible, QString* error) const;
  // Grows the canvas of the document with `session_id` by `margins` (Canvas Size's work, the
  // Background extended) and adds each image, scaled to the new canvas if needed, as a pixel
  // layer over it (openai::expand_layer_image: clear over the original but a seam band), all as
  // one undo step. Returns the layers added; -1 when
  // that document has closed or its canvas is no longer `canvas_before`.
  int add_openai_expanded_layers(std::int64_t session_id, const std::vector<QImage>& images, QSize canvas_before,
                                 QMargins margins, const QString& name, LayerId* added_top = nullptr,
                                 ImageToolsProvider provider = ImageToolsProvider::OpenAi);
  // Variations (docs/openai-images.md#variations): the content revision of a layer, or none when
  // the document or layer is gone; a swap of a result layer's pixels for another variation
  // (same size and place, no history step), refused when the layer changed since `expected`.
  [[nodiscard]] std::optional<std::uint64_t> openai_layer_revision(std::int64_t session_id, LayerId layer_id) const;
  bool openai_replace_layer_pixels(std::int64_t session_id, LayerId layer_id, std::uint64_t expected_revision,
                                   const QImage& image, std::uint64_t* revision);
  // Edge blend: a result layer's mask over `region` replaced by `coverage` with `feather`, no
  // history step, refused when the layer changed since `expected_revision`.
  bool openai_set_layer_mask(std::int64_t session_id, LayerId layer_id, std::uint64_t expected_revision, QRect region,
                             const QImage& coverage, double feather, std::uint64_t* revision);
  // Edit and Remove into the active layer: its pixels over `region` (RGBA8, transparent where it
  // has none), refused with *error unless it is an unlocked pixel layer in an 8-bit document; and
  // the write of a composed region back into it, growing a layer with transparency to cover the
  // region (an opaque layer stays opaque), with an undo step when `push_undo`.
  bool openai_active_layer_region(QRect region, std::int64_t* session_id, LayerId* layer_id, std::uint64_t* revision,
                                  QImage* pixels, QString* error) const;
  bool openai_write_into_layer(std::int64_t session_id, LayerId layer_id, std::uint64_t expected_revision, QRect region,
                               const QImage& composed, bool push_undo, std::uint64_t* revision,
                               ImageToolsProvider provider = ImageToolsProvider::OpenAi);
  // Animate: each GIF the API returned opens as a new untitled document, one layer per frame,
  // frame 1 on top and every delay in the layer name, as opening an animated GIF does
  // (docs/animation.md). Returns the documents added.
  int add_openai_animation_documents(const std::vector<QByteArray>& gifs);
  // The same from frames already decoded (Animate's full-color sheets, sliced).
  int add_openai_animation_frame_documents(std::vector<std::vector<openai::GifFrame>> animations,
                                           ImageToolsProvider provider = ImageToolsProvider::OpenAi);
  // Split Layers (Gemini): `pictures`, back to front and each covering the canvas, as pixel
  // layers trimmed to what they draw, named by `names` (one per picture), in a new folder above
  // the selection, as one undo step. Returns the layers added; -1 when the document with
  // `session_id` has closed or its canvas is no longer `canvas_before`.
  int add_image_tools_split_layers(std::int64_t session_id, const std::vector<QImage>& pictures, QSize canvas_before,
                                   const QStringList& names, const QString& folder_name, ImageToolsProvider provider);
  // Upscale (Gemini): the picture as a new untitled document of its own size.
  bool add_image_tools_document(const QImage& picture, const QString& name, ImageToolsProvider provider);
  // Help > Search Commands (command_search.hpp, GitHub issue 554): a popup listing every
  // enabled menu command, filtered as you type; Enter runs the chosen one. A second
  // request while it is open closes it.
  void show_command_search();
  // Help > Add Patchy to Applications Menu... / Remove Patchy from Applications Menu
  // (main_window_appimage_menu_entry.cpp): shown only when running from an AppImage,
  // unavailable when another tool or package already put Patchy in the menu.
  void refresh_appimage_menu_entry_action();
  void toggle_appimage_menu_entry();
  void set_appimage_menu_entry(bool add);
  // The one-time startup offer (Add / Not Now / Don't Ask Again): a notice bar above the
  // workspace, never a dialog in front of the window (GitHub issue 208). True when shown.
  bool offer_appimage_menu_entry();
  void close_appimage_menu_entry_offer();
  void schedule_appimage_menu_entry_offer(int delay_ms);
  // Marginal history bytes retained across all sessions, cached by the last
  // enforce_history_memory_budget run (push-time; slightly stale by design).
  // The wasm memory telemetry (ui/wasm_memory_telemetry.cpp) reads it at 1 Hz.
  [[nodiscard]] std::size_t history_retained_bytes() const noexcept {
    return last_history_retained_bytes_;
  }

  // The toolbar right-click menu: the panel and toolbar toggles and Reset Panels.
  QMenu* createPopupMenu() override;

  // View > Screen Mode (GitHub issue 212; docs/screen-modes.md):
  // Standard, the window full screen with every bar and panel, or full screen with the
  // canvas alone. F cycles them, Esc returns to Standard; never persisted.
  enum class ScreenMode { Standard, FullScreenWithMenus, FullScreen };
  [[nodiscard]] ScreenMode screen_mode() const noexcept { return screen_mode_; }
  void set_screen_mode(ScreenMode mode);
  void cycle_screen_mode();
  // View > Hide Panels (Tab, GitHub issue 584; docs/screen-modes.md): hides the toolbars
  // and the panel column, and shows again exactly the ones it hid. Never persisted; a
  // screen-mode change and closing the window show them first.
  [[nodiscard]] bool panels_hidden() const noexcept { return panels_hidden_; }
  void set_panels_hidden(bool hidden);
  // The Home Screen hides the toolbars, the panel column and the status bar while it shows
  // (GitHub issue 750 follow-up; docs/screen-modes.md, "Home Screen"), apart from Hide Panels
  // and never persisted.
  [[nodiscard]] bool home_screen_chrome_hidden() const noexcept { return home_screen_chrome_hidden_; }
  // File > Revert (F12, GitHub issue 584): reloads the active document from its file,
  // dropping unsaved changes after one question, in the same tab position.
  [[nodiscard]] bool active_document_can_revert() const;
  void revert_active_document();
  // The same rule for any open document (the document tab's Revert, issue 619).
  [[nodiscard]] bool session_can_revert(const DocumentSession& target_session) const;
  // Opening a file again after its disk copy changed (docs/document-tabs.md, "A file that
  // changed on disk"). False for a script, an unattended run, and while a dialog, a preview
  // or a save or filter wait is up: the open then only switches to the document.
  [[nodiscard]] bool changed_file_prompt_allowed() const;
  // Whether a document that can reload shows another version of its file than the disk
  // holds. Stats and opens that file, so only for a file the user is opening.
  [[nodiscard]] bool session_file_changed_on_disk(const DocumentSession& target_session) const;
  // Another document of `stale_session`'s file that does match the disk, else null.
  [[nodiscard]] DocumentSession* session_matching_disk(const DocumentSession& stale_session);
  void ask_to_reload_changed_file(std::int64_t session_id);
  // Revert's and Reload's shared steps after the question. False when the file did not
  // open, with the document untouched.
  bool replace_session_with_its_file(std::int64_t session_id);

  // The first show starts the Home Screen's hiding (home_screen_chrome_ready_).
  void setVisible(bool visible) override;

protected:
  bool eventFilter(QObject* watched, QEvent* event) override;
  bool nativeEvent(const QByteArray& event_type, void* message, qintptr* result) override;
  void changeEvent(QEvent* event) override;
  void closeEvent(QCloseEvent* event) override;
  void showEvent(QShowEvent* event) override;
  void keyPressEvent(QKeyEvent* event) override;
  void dragEnterEvent(QDragEnterEvent* event) override;
  void dragMoveEvent(QDragMoveEvent* event) override;
  void dropEvent(QDropEvent* event) override;

private:
  struct ClipboardPayload {
    PixelBuffer pixels;
    QPoint origin;
    std::vector<Layer> layers_top_to_bottom{};
    // Sources referenced by copied smart-object layers so a cross-document paste can
    // adopt them into the target's store (shared_ptr payloads: copies are cheap).
    std::vector<SmartObjectSource> smart_object_sources{};
    QString source_document_path{};
    // Native FEid/FXid records for copied filtered Smart Object instances. Paste
    // adopts each raw record directly under a fresh `placed` uuid.
    std::vector<SmartFilterEffectsRecord> smart_filter_effect_records{};
    // Pattern tiles referenced by copied layers' styles (Pattern Overlay / Bevel
    // Texture), adopted the same way on paste (implicitly shared pixels).
    std::vector<PatternResource> pattern_resources{};
    // Pixel copies: the top-left of the artboard they were copied from, so Paste in Place
    // onto another artboard keeps their place on the artboard (docs/artboards.md).
    std::optional<QPoint> source_artboard_origin{};
    // Pixel copies: the session they were copied from, so Paste can put them back in place
    // in that document (GitHub issue 193, docs/tools.md "Clipboard pixel placement").
    std::int64_t source_session_id{0};
    // Copied path components (GitHub #555): the selected shapes' subpaths, groups and ops kept,
    // and when they came from a shape layer, that layer with only them (a paste that makes a new
    // layer clones it; pattern_resources holds its tiles).
    std::optional<patchy::VectorPath> path_components{};
    std::vector<Layer> path_components_layer{};
  };

  // Defaults match the Round startup preset (brush_presets.cpp); load_tool_settings()
  // restores the stored values over them (GitHub issue 254, docs/tool-options.md).
  struct BrushToolSettings {
    int size{12};
    OpacityValue opacity;
    int flow{100};
    int softness{20};
    bool airbrush{false};
  };

  class PreviewDialogEditLock {
  public:
    explicit PreviewDialogEditLock(MainWindow& window) noexcept;
    PreviewDialogEditLock(const PreviewDialogEditLock&) = delete;
    PreviewDialogEditLock& operator=(const PreviewDialogEditLock&) = delete;
    PreviewDialogEditLock(PreviewDialogEditLock&& other) noexcept;
    PreviewDialogEditLock& operator=(PreviewDialogEditLock&& other) = delete;
    ~PreviewDialogEditLock();

    void release() noexcept;

  private:
    MainWindow* window_{nullptr};
  };

  friend class MainWindowTestAccess;
  // Layer dialogs (Shape Appearance, Layer Style, adjustment settings) refuse
  // to open while a Free Transform, Warp, or path transform session is
  // pending: their edits would land under the session's baked preview and
  // only surface at commit. Returns true (after a status message) when a
  // session blocks the dialog, like Photoshop greying those commands out.
  bool refuse_layer_dialog_during_transform();
  // Drives the profiling stress test through MainWindow's private API
  // (main_window_stress_test.cpp).
  friend class StressTestRunner;
  // The scripting engine reaches sessions, undo, and the text pipeline through
  // MainWindow's private API (script_engine.cpp); the JS wrapper objects go
  // through ScriptEngineHost services, never through MainWindow directly.
  friend class ScriptEngineHost;
  // Hosts a floated document's canvas; forwards close/activate/drag events back
  // into the private session machinery (document_float_window.cpp).
  friend class DocumentFloatWindow;

  // Preferences entry for the stress test: warning dialog, close-all, run,
  // results dialog. The scenario core shared with the CLI path lives in
  // run_stress_test_scenario.
  void run_stress_test_interactive(StressPreset preset);
  [[nodiscard]] StressReport run_stress_test_scenario(const StressTestOptions& options);

  void create_actions();
  // create_actions() build phases, called in the historical construction order
  // (menu bar, tool palette, Options bar, translation binding). The shared
  // ActionBuildContext is defined in main_window_actions_internal.hpp; the
  // builders live in main_window_actions_menus.cpp,
  // main_window_actions_tool_palette.cpp and main_window_actions_options_bar.cpp,
  // while bind_action_translations stays in main_window_actions.cpp.
  void build_menu_bar_actions(ActionBuildContext& ctx);
  void build_tool_palette(ActionBuildContext& ctx);
  void build_tool_palette_position_menu();
  void build_options_bar(ActionBuildContext& ctx);
  void bind_action_translations(ActionBuildContext& ctx);
  // Forgets the cached Linux preference so the next use_custom_window_chrome() re-reads
  // it (tests; the app decides once per process).
  static void reset_window_chrome_gate_cache();
  // Replaces the global-menu probe (tests; nullopt probes again on the next call).
  static void set_global_menu_bar_probe_for_testing(std::optional<bool> global);
  void configure_window_chrome();
  void position_window_chrome_controls();
  void ensure_native_resizable_frame();
  void resync_native_frame_geometry();
  void restore_maximized_under_cursor(QPoint global_cursor);
  void restore_window_from_maximize();
  // normalGeometry(), except after a return from full screen to maximized on Windows,
  // where Qt reports the maximized size (maximized_return_normal_geometry_).
  [[nodiscard]] QRect normal_bounds() const;
  // Screen modes (main_window_chrome.cpp). What Standard showed, captured on leaving it.
  struct StandardScreenChrome {
    bool maximized{false};
    QRect normal_geometry;
    bool menu_bar{true};
    bool panel_column{true};
    int panel_column_width{0};
    bool tab_bar{true};
    bool status_bar{true};
    std::vector<std::pair<QPointer<QToolBar>, bool>> toolbars;
  };
  void build_screen_mode_actions(QMenu& view_menu);
  void apply_screen_mode_chrome(ScreenMode mode);
  void restore_standard_screen_chrome();
  void set_screen_mode_shortcut_host(bool host);
  void refresh_screen_mode_actions();
  // The tool palette footer's screen mode button (GitHub issue 212): icon and tooltip
  // follow the current mode and the cycle command's key.
  void refresh_screen_mode_button();
  void show_screen_mode_hint();
  void hide_screen_mode_hint();
  void schedule_screen_mode_window_state_sync();
  void sync_screen_mode_to_window_state();
  // True when Escape left a full-screen mode (the canvas's unused Escape, keyPressEvent).
  bool exit_full_screen_on_escape();
  // True where a press on the menu bar acts as the window title bar: not over a menu
  // title and not over the minimize/maximize/close controls. Shared by the Win32
  // WM_NCHITTEST path (HTCAPTION, so the OS owns drag, double-click and snap) and the
  // Qt-level path in eventFilter (Linux, where the drag becomes a startSystemMove; the
  // offscreen platform).
  [[nodiscard]] bool title_bar_drag_area_contains(QPoint menu_bar_position) const;
  void clamp_window_to_available_screen();
  // The tallest client area that keeps the whole frame on the window's screen:
  // the available height less the decorations outside the client area and, on
  // Wayland, a strip for a shell panel the compositor never reports. -1 with no
  // screen.
  [[nodiscard]] int available_window_height() const;
  // Lowers the expanded panel floors (later sections first, the Layers group last)
  // until the window's minimum height fits available_window_height(), so a small
  // screen or a large interface scale never leaves the bottom of the column
  // off-screen (GitHub issue 108).
  void fit_right_dock_floors_to_screen();
  // The same after a panel's minimum grew: takes back what that grew the window past the
  // screen, from `height_before` (#213).
  void fit_right_dock_floors_after_growth(int height_before);
  void save_window_geometry() const;
  bool restore_window_geometry();
  // The panel column's first show: measure the content-fit width once laid out.
  bool handle_right_dock_resize_event(QObject* watched, QEvent* event);
  // A width the user or a script picks for the panel column (clamped, never snapped).
  void set_right_dock_stack_width(int width);
  // Sets the workspace splitter so the panel column is exactly `width` wide.
  void apply_right_column_width(int width);
  // The column edge was dragged: snaps to the content-fit width nearby, else keeps the
  // dragged width as picked.
  void handle_right_column_moved();
  void reapply_right_dock_stack_width();
  void update_right_dock_minimum_width();
  bool handle_window_resize_event(QObject* watched, QEvent* event);
  void update_window_resize_cursor(Qt::Edges edges);
  void clear_window_resize_cursor();
  bool handle_spacebar_canvas_pan_event(QObject* watched, QEvent* event);
  bool handle_opacity_digit_key_event(QObject* watched, QEvent* event);
  [[nodiscard]] bool spacebar_canvas_pan_target_in_window(QWidget* widget) const noexcept;
  [[nodiscard]] bool spacebar_canvas_pan_target_is_canvas(QWidget* widget) const noexcept;
  [[nodiscard]] bool spacebar_canvas_pan_blocked_by_text_input(QWidget* widget) const noexcept;
  // The application-wide cursor of a Space hold the window took for a panel: the canvas's own
  // Hand cursor while the pointer is over the canvas or the drag began there (the magnifier
  // for Ctrl and Alt, the cursor of the drag's mode), else the open hand, or the closed hand
  // during a pan begun over a panel. Clears it once Space and the button are both up.
  void refresh_spacebar_canvas_pan_cursor();
  void update_spacebar_canvas_pan_cursor(const QCursor& cursor);
  void clear_spacebar_canvas_pan_cursor();
  void reset_spacebar_canvas_pan();
  void update_pen_cursor_override(QObject* watched, QEvent* event);
  void set_canvas_pen_cursor_override(bool active);
  void update_pen_hover_tooltip(QObject* watched, QEvent* event);
  void show_pen_hover_tooltip();
  void cancel_pen_hover_tooltip();
  void resize_window_from_global_point(QPoint global_position);
  void set_window_screen_size(QSize physical_size);
  void create_docks();
  // Window menu toggles for the side panels and the two toolbars, sorted by their current
  // text each time the menu opens (GitHub issue 163). Runs once, after create_docks.
  void install_window_panel_entries();
  void sort_window_panel_entries();
  // The panel and toolbar toggles in the current language's alphabetical order.
  [[nodiscard]] std::vector<QAction*> sorted_window_panel_actions() const;
  void add_window_toolbar_entries(QMenu& menu) const;
  // Photoshop's rule for a panel picked from the Window menu: one that is open, in
  // front and expanded closes; any other opens, comes to the front and expands.
  void toggle_window_panel(const QString& panel_id);
  void show_panel(const QString& panel_id);
  // Right-click on a panel's title row or tab: collapse/expand, close, the panel
  // toggles, Show Panel Titles and Reset Panels.
  void show_panel_header_menu(const QString& panel_id, const QPoint& global_position, bool on_tab_bar);
  // The saved panel layout (docs/right-docks.md "Saved panel layout"): which panels and
  // toolbars are closed, which are collapsed, the tab group's tab order and front panel,
  // the section order and heights, and a picked column width. Read once after the window geometry, written on a consented close;
  // offscreen runs skip both (panel_layout_persists).
  static bool panel_layout_persists();
  void save_panel_layout();
  void restore_panel_layout();
  void write_panel_layout();
  void read_panel_layout();
  QStringList collapsed_panel_names();
  void apply_collapsed_panels(const QStringList& collapsed);
  // Window > Reset Panels: the first-launch layout, column width and title rows included.
  void reset_panels();
  // Window > Show Panel Titles (GitHub issue 721): the column's title rows and the
  // entry's check mark together.
  void set_panel_titles_visible(bool visible);
  void create_palette_dock(std::vector<PanelSpec>& specs);
  // The Assets panel (GitHub issue 751, docs/assets-panel.md): layers kept for reuse in any
  // document. Not in the browser build, whose user libraries do not outlive the page.
  void create_assets_dock(std::vector<PanelSpec>& specs);
  // The Glyphs panel (GitHub issue 900, docs/glyphs-panel.md): a font's characters, to put into
  // the text being edited.
  void create_glyphs_dock(std::vector<PanelSpec>& specs);
  // Tells the panel the font the options bar shows and whether a text is open. Coalesced: a
  // selection change and a pick reach it once, when the events at hand are through.
  void queue_glyphs_panel_sync();
  void sync_glyphs_panel();
  // Puts a picked character in at the caret or over the selection, in its own font, as one Undo
  // step; what is typed next keeps the format it had. `by_key` leaves the keyboard in the panel.
  void insert_glyph_into_text(const GlyphCell& cell, bool by_key);
  void insert_character_into_editor(QTextEdit& editor, const QString& text, const QString& family, const QString& style);
  // The Glyphs panel's other forms of the one character selected in the text (GitHub issue 900).
  std::optional<SelectedLetter> selected_letter_in(const QTextEdit& editor) const;
  void set_selected_letter_form(QTextEdit& editor, const std::optional<psd::PsdPickedGlyph>& form);
  void apply_letter_form(const std::optional<psd::PsdPickedGlyph>& form, bool by_key);
  // Saves each selected root layer (a group with its children) as one asset in the panel's
  // current category. Reads the document only: no undo step.
  void add_selected_layers_to_assets();
  // The same for the given layers of `source` (a Layers-panel drag onto the panel). Returns
  // how many assets were handed to the library's worker to be written.
  int add_layers_to_assets(DocumentSession& source, std::vector<LayerId> ids);
  // The panel's double-click and Place entry: into the active document, centered.
  void place_assets_in_active_document(const QStringList& asset_ids);
  // An asset drag over a session canvas (tab page or float) or a document tab: accepts it
  // as a copy and defers the placement. File-drop and layer-drag handlers never see it.
  bool handle_asset_drag_event(QObject* watched, QEvent* event);
  // Lists every asset still being written by the library's worker (window close: an asset
  // the user just added must not stay unlisted).
  void finish_pending_asset_writes();
  // The Color panel (GitHub issue 365): a pick sets the foreground, or the background
  // when Alt was held at the press.
  void create_color_dock(std::vector<PanelSpec>& specs);
  void apply_color_panel_pick(QColor color, bool background);
  // The release of a Color panel drag: writes the pair and refreshes the gradient preview
  // that the drag's moves left for it (GitHub issue 464).
  void finish_color_panel_drag();
  [[nodiscard]] bool color_drag_in_progress() const;
  // A drag in a Foreground, Background or Text Color window's field, hue strip or wheel
  // counts as a color drag until its release or the window closing (GitHub issue 609).
  void track_color_window_drag(QDialog& dialog);
  // The foreground change every color control shares (GitHub issue 371): the canvas
  // foreground, an open text session's selection, and the live shape paint, exactly what the
  // Foreground Color window has always done.
  void apply_foreground_color(QColor color);
  // Palette (indexed) mode plumbing. Every document-palette mutation goes through
  // these so the undo snapshot, the revision bump (app-globally unique values,
  // keying the canvas LUT cache), the indexed_palette export mirror, and the UI
  // refreshes stay in lockstep.
  [[nodiscard]] static std::uint64_t next_palette_revision() noexcept;
  [[nodiscard]] std::vector<RgbColor> displayed_palette_colors();
  [[nodiscard]] std::vector<std::string> displayed_palette_names();
  void set_document_palette(std::vector<RgbColor> colors, const QString& undo_label, const QString& status_message,
                             std::vector<std::string> names = {});
  void rename_palette_entry(int index);
  void apply_palette_entry_name(int index, const QString& name);
  void apply_palette_entry_color(int index, RgbColor color, bool remap_pixels, const QString& undo_label);
  void edit_palette_entry(int index);
  void swap_palette_entries(int from_index, int to_index);
  void copy_selected_palette_color();
  void paste_clipboard_color_to_palette();
  // Save-dialog defaults, adjusted for palette-mode documents: BMP preselects an
  // exact indexed encoding at the palette's depth so a plain OK writes the
  // document palette verbatim. persist_image_save_defaults keeps those automatic
  // choices out of the global defaults so RGB documents are unaffected.
  [[nodiscard]] ImageSaveOptions image_save_defaults_for_document();
  void persist_image_save_defaults(const ImageSaveOptions& options);
  void add_palette_entry_from_foreground();
  void remove_palette_entry(int index);
  void extract_palette_from_image();
  void load_palette_from_file();
  void save_palette_to_file();
  void convert_document_to_indexed();
  void convert_document_to_rgb();
  // Image > Mode > 8/16/32 Bits/Channel (docs/high-bit-depth.md): undoable.
  void convert_document_bit_depth(BitDepth depth);
  void refresh_bit_depth_actions();
  // Edit > Convert to Color Profile (docs/rgb-profiles.md).
  void convert_to_profile_dialog();
  // One undo step: converts the active document's pixels from its RGB profile to
  // `destination` (empty = sRGB). Returns an error message, empty on success.
  [[nodiscard]] QString convert_active_document_to_profile(std::span<const std::uint8_t> destination,
                                                           RenderingIntent intent, bool black_point_compensation);
  // Why Convert to Color Profile is unavailable for the active document; empty when it is.
  [[nodiscard]] QString convert_to_profile_blocker() const;
  void snap_layers_to_palette(bool active_layer_only);
  void refresh_palette_panel();
  void refresh_palette_mode_chip();
  void refresh_hdr_exposure_control();
  // `announce` false keeps the status bar's message (an open's import notes, GitHub issue 487).
  void maybe_offer_indexed_palette_adoption(bool announce = true);
  // The Affinity "Image" layer import choice (keep embedded smart objects or
  // convert to plain pixel layers); asks unless imports/afImageLayers decides.
  void maybe_convert_af_image_layers(Document& target);
  // Whether that call would ask (placed images and the "ask" setting); the question alone,
  // returning whether to convert; and the conversion itself.
  [[nodiscard]] static bool af_image_layers_question_pending(const Document& target);
  bool ask_af_image_layers_conversion(std::size_t placed);
  static void convert_af_image_layers(Document& target);
  void schedule_palette_compliance_check();
  void run_palette_compliance_check();
  void configure_canvas(CanvasWidget* canvas);
  void activate_document_tab(int index);
  // Makes `canvas` the active document (canvas_). The only writer of canvas_ after
  // construction; every activation source (tab switch, float window, canvas focus)
  // funnels through here so text-editor settle and panel refresh stay consistent.
  void activate_document_canvas(CanvasWidget* canvas, const std::function<void()>& progress = {});
  bool close_document_tab(int index);
  // AlreadyConfirmed: the caller has settled the save-changes question (the quit loop in
  // closeEvent), so the document closes without asking again.
  enum class CloseConfirmation { Ask, AlreadyConfirmed };
  bool close_document_session(DocumentSession& target_session,
                              CloseConfirmation confirmation = CloseConfirmation::Ask);
  bool close_active_document();
  void close_other_document_tabs(int index);
  // Close Others for any document, tabbed or floated: every other session closes.
  void close_other_document_sessions(std::int64_t keep_id);
  void close_all_document_tabs();
  // Float in Window / Dock to Tabs: moves the session's canvas between the tab
  // widget and its own DocumentFloatWindow. Refused while the preview-dialog
  // edit lock is held.
  void float_document_session(DocumentSession& target_session);
  // Tab tear-off gesture: floats the tab's document at the cursor and hands the
  // drag to the OS (startSystemMove) so the window keeps following in one motion.
  void tear_off_document_tab(int index, QPoint global_position);
  void dock_document_session(DocumentSession& target_session);
  void float_active_document();
  void dock_active_document();
  void consolidate_all_to_tabs();
  void float_all_documents();
  // Photoshop's arrange semantics: both float every document first, then lay the
  // float windows out over the document workspace (grid / staggered stack).
  void tile_float_windows();
  void cascade_float_windows();
  // The region Tile/Cascade (and new floats) arrange windows over: the tab-widget
  // area in global coordinates, so the tool palette, options bar, and panels stay
  // visible. Falls back to the screen's work area when the workspace is degenerate.
  [[nodiscard]] QRect document_workspace_global() const;
  bool handle_float_window_close_request(DocumentFloatWindow* window);
  void handle_float_window_activated(DocumentFloatWindow* window);
  // A float window moved: if the user is dragging it (left button held), arm the
  // dock-on-drop check. Programmatic moves (creation, tile, cascade) never arm.
  void handle_float_window_drag_moved(DocumentFloatWindow* window);
  // The strip a dragged float docks into when dropped there: the tab bar's global
  // rect (or the tab widget's top strip when no tabs are left).
  [[nodiscard]] QRect float_dock_zone_global() const;
  void maybe_dock_float_at(DocumentFloatWindow* window, QPoint global_position);
  // "Release here to dock" affordance: lights the tab strip while a dragged
  // float hovers the dock zone.
  void update_float_dock_highlight(QPoint global_position);
  void set_float_dock_highlight_visible(bool visible);
  // The translucent accent overlay lighting the tab strip (a float about to
  // dock) or one tab (a layer drag hovering it); document_tabs_ coordinates.
  void show_tab_strip_highlight(QRect geometry);
  void hide_tab_strip_highlight();
  [[nodiscard]] DocumentSession* session_for_float_window(DocumentFloatWindow* window) noexcept;
  // Successor for canvas_ after a close: the current tab's canvas, else the most
  // recent floated session, else null (null iff sessions_ is empty).
  [[nodiscard]] CanvasWidget* fallback_active_canvas() noexcept;
  [[nodiscard]] bool any_document_floated() const noexcept;
  void show_document_tab_context_menu(const QPoint& position);
  // The document menu of a floated document, opened at `global_position` (a right-click on
  // its window's title bar, Windows only: docs/float-windows.md). Activates the document
  // first, as any click on a float does.
  void show_float_window_context_menu(DocumentFloatWindow* window, QPoint global_position);
  // The one list both menus show (docs/document-tabs.md): a tab's entries, with Dock to
  // Tabs in place of Float in Window for a floated document. Every entry acts on that
  // session, found by id when it runs.
  void populate_document_context_menu(QMenu& menu, std::int64_t session_id);
  [[nodiscard]] bool confirm_close_session(DocumentSession& target_session);
  // A close that walks several documents (quit, Close All, Close Others) runs inside a
  // batch: while two or more of its documents still have unsaved changes, the Save
  // changes prompt adds No to All, which discards every document still waiting in the
  // batch without asking again (local-041). Nested scopes join the outer batch.
  struct CloseBatch {
    std::vector<std::int64_t> pending_ids;
    bool discard_all = false;
  };
  class CloseBatchScope {
   public:
    CloseBatchScope(MainWindow& window, std::vector<std::int64_t> session_ids);
    ~CloseBatchScope();
    CloseBatchScope(const CloseBatchScope&) = delete;
    CloseBatchScope& operator=(const CloseBatchScope&) = delete;

   private:
    MainWindow& window_;
    bool owns_ = false;
  };
  std::optional<CloseBatch> close_batch_;
  [[nodiscard]] bool maybe_save_session(DocumentSession& target_session);
  void refresh_document_tab_titles();
  void refresh_document_window_title();
  // Sets documentTabsInactive on the document tab bar when the current tab's
  // document is not the active one (a float holds it), so the current tab
  // paints unselected; repolishes only on a change.
  void refresh_document_tab_active_state();
  // Window > Documents: one checkable entry per open session (checked = active),
  // rebuilt when the Window menu opens; triggering one activates that session by id.
  // With no document open the submenu and the separator above it are hidden.
  void rebuild_window_document_entries();
  void set_session_saved(DocumentSession& target_session);
  void mark_session_modified(DocumentSession& target_session);
  [[nodiscard]] bool session_is_modified(const DocumentSession& target_session) const noexcept;
  // True while any open document has changes a close would ask about: the tab's "*", by
  // confirm_close_session's rule (a script's return copy never counts). The web build
  // mirrors it to the page's leave prompt from refresh_document_window_title.
  [[nodiscard]] bool has_unsaved_documents() const noexcept;
  // True while any canvas runs a pointer gesture, a transform, a crop session, or an
  // inline text edit (the scripting host's manual-edit check and the recovery
  // timer's busy check share it).
  [[nodiscard]] bool any_canvas_interaction_active() const;
  // True while any canvas runs a processing operation or a blocking processing wait, or a
  // save pumps events while it writes the document. Those pumps dispatch timers and posted
  // events while a worker (or the paused writer) reads the live document, so automation
  // (MCP calls, script timers and callbacks) waits until they end
  // (docs/ai-control.md#processing-waits).
  [[nodiscard]] bool document_processing_wait_active() const;
#ifndef Q_OS_WASM
  void start_document_recovery();
  [[nodiscard]] bool recovery_busy() const;
  void discard_recovery_for_session(std::int64_t session_id);
  // Opens one recovery copy as a new modified session (main_window_files.cpp).
  bool open_recovered_document(const QString& psb_path, const QString& title, const QString& original_path,
                               std::int64_t* session_id);
  // The recovery lifecycle (timer, folder, marks, background write, orphan reopen)
  // lives in DocumentRecoveryCoordinator; it reaches this window only through the
  // RecoveryHost adapter defined in main_window_recovery.cpp. The public recovery
  // members above forward to it.
  class RecoveryHostAdapter;
  // shared_ptr, not unique_ptr: the adapter is complete only in main_window_recovery.cpp,
  // and shared_ptr captures its deleter there.
  std::shared_ptr<RecoveryHostAdapter> recovery_host_;
  DocumentRecoveryCoordinator* recovery_coordinator_{nullptr};
#endif
  // Display title shared by tab text and float-window titles: "Untitled" fallback
  // plus the modified '*' suffix.
  [[nodiscard]] QString session_display_title(const DocumentSession& target_session) const;
  // Where a document's file is, for the document tab tooltip and the Properties panel's
  // File line (docs/document-tabs.md, "Full path"): the full path with native separators,
  // or empty when it has none (never saved, an embedded Smart Object's contents).
  [[nodiscard]] static QString session_file_path_text(const DocumentSession& target_session);
  // What shows instead of a path when session_file_path_text is empty.
  [[nodiscard]] QString session_no_file_text(const DocumentSession& target_session);
  // Sets a document tab's title and its full-path tooltip together.
  void set_document_tab_label(int tab_index, const DocumentSession& target_session);
  // The Properties panel's File line for the active document.
  void refresh_properties_document_path();
  [[nodiscard]] DocumentSession* session_for_canvas(CanvasWidget* canvas) noexcept;
  [[nodiscard]] const DocumentSession* session_for_canvas(CanvasWidget* canvas) const noexcept;
  [[nodiscard]] DocumentSession* session_with_id(std::int64_t session_id) noexcept;
  // The open document whose file is `path` (compared by file_identity_key), else null.
  [[nodiscard]] DocumentSession* session_for_file_path(const QString& path);
  [[nodiscard]] std::vector<DocumentSession*> open_smart_object_child_sessions(std::int64_t parent_session_id);
  void activate_document_session(DocumentSession& target_session);
  // The active document's session (resolved through canvas_), or null when no
  // document is open. session()/document() are the throwing conveniences.
  [[nodiscard]] DocumentSession* active_session() noexcept { return session_for_canvas(canvas_); }
  [[nodiscard]] const DocumentSession* active_session() const noexcept { return session_for_canvas(canvas_); }
  [[nodiscard]] Document& document();
  [[nodiscard]] const Document& document() const;
  [[nodiscard]] DocumentSession& session();
  [[nodiscard]] const DocumentSession& session() const;
  [[nodiscard]] bool has_active_document() const noexcept;
  // 72 PPI default matches the New Document screen presets and kUntaggedImportPpi;
  // print presets pass their own 300.
  // An empty `title` is "Untitled-N". The empty layer above the Background follows
  // `add_empty_layer` (the New Document checkbox), else the newDocument/addEmptyLayer
  // preference (GitHub issue 363; default on).
  void reset_document(std::int32_t width, std::int32_t height, QColor background, QString history_label,
                      double resolution_ppi = 72.0, QString title = {},
                      std::optional<bool> add_empty_layer = std::nullopt);
  void create_clipboard_document(const QImage& image, QString history_label, QString title = {});
  void create_new_document();
  void resize_image_dialog();
  // File > File Info and File > Strip All Metadata (docs/file-info.md). With
  // `watermarks_scan`, it opens on the Watermarks page with the scan already run.
  void show_file_info_dialog(bool watermarks_scan = false);
  void add_invisible_watermark();
  // Preferences > Watermarks (docs/watermarks.md, main_window_watermarks.cpp). The mark a
  // save to `extension` adds, asking first in Ask mode unless `quiet`; empty for none.
  [[nodiscard]] std::optional<SaveWatermark> watermark_for_save(const QString& extension,
                                                                const ImageSaveOptions& options, bool quiet);
  // "Basic plus my name and copyright" (docs/file-info-save-stamp.md, "Saved metadata preference"):
  // before a save to a format that carries metadata, adds the stored name, copyright and
  // contact to the document's File Info when it lacks the name, asking first unless the
  // user chose to always add (quiet saves never ask, and skip when asking is on). Skip is
  // remembered for the document. Returns true when the File Info changed.
  bool add_personal_metadata_for_save(const QString& extension, bool quiet);
  // "Check opened images for watermarks": scans a just-opened document's composite on a
  // tracked worker (a copy-on-write snapshot; never the UI thread), shows the status-bar
  // indicator while any check runs, and a non-modal notice when something is found.
  // Closing the document cancels its check.
  void start_open_watermark_check(std::int64_t session_id);
  void cancel_open_watermark_check(std::int64_t session_id);
  void refresh_watermark_check_indicator();
  void show_watermark_found_notice(std::int64_t session_id, const QString& file_name, const QStringList& found);
  std::map<std::int64_t, std::shared_ptr<patchy::ai::InferenceCancel>> watermark_checks_;
  QWidget* watermark_check_indicator_{nullptr};
  // Why the active layer cannot take an invisible watermark (translated), or empty.
  [[nodiscard]] QString invisible_watermark_target_problem();
  void strip_all_metadata();
  // Image Size for the dialog, doc.resizeImage and MCP: `method` is a core ResampleMethod
  // (Automatic resolves inside resize_image_and_layers).
  bool resize_document_image(DocumentSession& target, int width, int height, ResampleMethod method,
                             std::function<bool()> keep_running = {});
  void resize_canvas_dialog();
  // Image > Crop to Selection (Advanced): the Canvas Size dialog prefilled with the
  // selection rect as its frame.
  void crop_to_selection_advanced();
  // Image > Trim... (GitHub issue 297): crops the canvas to the composite's content,
  // cutting transparent or corner-colored edges.
  void trim_canvas_dialog();
  // Shared apply for Canvas Size and the advanced crop: `frame` is the new canvas in
  // current document coordinates (core `resize_canvas_to_frame`).
  void apply_canvas_size(Rect frame, QColor extension_color, bool crop_layers, bool delete_off_canvas_layers,
                         const QString& history_label);
  // apply_canvas_size's work without its history step or status line (the caller pushes the
  // undo snapshot; OpenAI Expand folds it into one step with its layers). Returns the layers
  // deleted.
  std::size_t resize_canvas_without_history(Rect frame, QColor extension_color, bool crop_layers,
                                            bool delete_off_canvas_layers);
  // Shared gate for the whole-document geometry operations (Image Size, Canvas Size,
  // Crop, Rotate). Smart-object placements ride a document-space remap, so those are
  // allowed; native Smart Filter caches and unparsed placements still cannot follow.
  // Shows the matching status error and returns true when the caller must abort.
  [[nodiscard]] bool refuse_document_geometry_change();
  // Crop on a document with artboards: Photoshop leaves the document as it is, and so does
  // Patchy, with a status line (docs/artboards.md, "Feature interactions").
  [[nodiscard]] bool refuse_crop_with_artboards();
  // Re-renders every editable embedded and every resolvable linked smart object in
  // `target` from its immutable source after a geometry change that RESAMPLED the
  // previews (Image Size). Photoshop's Image Size stays non-destructive; without this
  // the layer would keep the bilinear-scaled preview even though the source is still
  // full resolution. Each linked file is read once per source element; a missing or
  // undecodable file keeps the resampled preview and is reported on the status bar.
  // Callers own the undo snapshot.
  void rerender_smart_object_previews(DocumentSession& target);
  // "Linked file X was not found" / "Could not decode X" for a linked layer whose file
  // cannot be re-rendered from, or an empty string when it can (or the layer is embedded).
  [[nodiscard]] QString linked_smart_object_problem_message(const Document& document, const Layer& layer,
                                                            const QString& parent_document_dir) const;
  // The text counterpart for Image Size: every text layer whose composed
  // patchy.text.transform now carries scale is re-rendered through it with the
  // free-transform commit's rules (Patchy-authored text folds the scale into its
  // size, runs and box dims; installed-font PSD point text re-renders crisp;
  // everything else keeps the resampled raster). Without this the raster is soft
  // and the next edit session shows the pre-resize size. Runs on the GUI thread
  // after the resized document is swapped in; callers own the undo snapshot.
  // Defined in main_window.cpp (it needs the text render machinery there).
  void rerender_text_layers_through_transforms(DocumentSession& target);
  void open_document();
  // What open_document_path does with a file a document already shows (GitHub issue 560):
  // switch to that document, asking Reload or Keep when the file changed on disk (File >
  // Open, Open Recent, drops, a second launch), or load another copy (app.open in scripts, which returns a new document, and Edit Contents).
  enum class OpenExisting { Activate, LoadCopy };
  // A PDF opened interactively shows in the PDF viewer (docs/pdf-viewer.md) unless `pdf`
  // is Import (Open Folder, tests that drive the Import PDF dialog, the viewer's Edit...)
  // or Preferences turned the viewer off (imports/pdfOpenInViewer).
  enum class PdfOpen { Viewer, Import };
  // A Photoshop template (.psdt, GitHub issue 767) opens as an untitled document named after
  // the template, a new one every time, so Save asks for a name. InPlace ties the document
  // to the file instead: Revert and the changed-file reload of a document that was saved as
  // a template, and Edit Contents of a linked template.
  enum class TemplateOpen { Untitled, InPlace };
  void open_document_path(QString path, OpenExisting existing = OpenExisting::Activate,
                          PdfOpen pdf = PdfOpen::Viewer, TemplateOpen template_open = TemplateOpen::Untitled);
  // Opens the viewer for `path`, or raises the one already showing it. False when the file
  // could not be opened there (the user was told) or this build has no viewer.
  bool open_pdf_viewer(const QString& path);
  // The viewer's Edit...: the Import PDF dialog over `viewer`, starting on `pages`, without
  // asking for the password again. True when pages opened for editing.
  bool import_pdf_pages_from_viewer(QWidget* viewer, const QString& path, const std::vector<int>& pages,
                                    const QString& password);
  // File > Open Folder: every supported image directly inside the picked folder
  // (natural name order, PDFs excluded) opens as its own document, the first one
  // active and the rest as background tabs. Also the target of a dropped or
  // command-line directory.
  void open_folder();
  // The testable core of open_folder; returns how many documents opened (0 when
  // the folder holds no supported image, with a status-bar message).
  int open_folder_path(const QString& directory);
  // A multi-file open (File > Open with several picks, a drop, command-line or forwarded
  // files, Open Folder) runs inside an open batch (GitHub issue 624): each file's open-time
  // prompts wait until the whole batch is open, so no Import Notes box shares the screen
  // with the next file's open progress dialog. Batches nest; the outermost end runs them.
  void begin_open_batch();
  void end_open_batch();
  // Runs a file's open-time prompts now, or holds them for the open batch's end.
  void run_or_hold_open_prompts(std::int64_t session_id, std::function<void()> prompts);
  void run_held_open_prompts(std::vector<std::pair<std::int64_t, std::function<void()>>> held);
  // Files as Layers (issue 25): image files become new layers of an open
  // document, one root per file, through a file drop on the Layers panel,
  // File > Import > Files as Layers, Paste with copied files, and
  // doc.importFilesAsLayers. See docs/import.md.
  // Where the new roots land (a Layers-panel drop target); nullopt means
  // directly above the active layer.
  struct LayerInsertionTarget {
    std::optional<LayerId> layer_id;
    LayerDropPosition position{LayerDropPosition::AboveItem};
  };
  enum class FailedFilesPolicy { SkipFailed, AbortOnAnyFailure };
  struct AddFilesAsLayersResult {
    std::vector<LayerId> added_root_ids_top_to_bottom;  // one per file that loaded
    QStringList failed_paths;                          // input order
    QStringList failure_messages;                      // "name: reason", parallel to failed_paths
    bool cancelled{false};                             // progress said stop; nothing was added
  };
  // Two phases. Every path decodes first through load_document_from_path (PSD
  // trees, SVG vectors, RAW defaults, PDF page 1, GIF frames, flat alpha as a
  // mask); a lone root is renamed to the file's base name and several roots are
  // wrapped in a pass-through folder named after it. progress(index, total) runs
  // before each decode (1-based; the UI drives its progress dialog and pumps
  // events there, scripts their interrupt check) and returning false cancels the
  // whole add. Then each file's root is copied into a staged copy of the target's
  // document with copy_layers_between_documents (keep-position placement: exact
  // when the sizes match, else centered on the canvas), the stack is repositioned
  // to drop_target, before_mutation runs once with the live session, and the
  // staged document replaces the live one. The session is re-resolved by id after
  // the decodes because the progress pump can close documents. Mutates the
  // target document only: no undo push, refresh, or selection. Empty ids with
  // *error set when nothing was added.
  AddFilesAsLayersResult add_files_as_layers(DocumentSession& target, const QStringList& paths,
                                             std::optional<LayerInsertionTarget> drop_target,
                                             FailedFilesPolicy policy,
                                             const std::function<bool(int, int)>& progress,
                                             const std::function<bool(DocumentSession&)>& before_mutation,
                                             QString* error);
  // The interactive wrapper shared by the panel drop, the Import command, and
  // Paste: the cancellable filesAsLayersProgressDialog ("Adding file N of M",
  // an event pump per file so the window keeps painting), one "Add files as
  // layers" snapshot, refresh, selection of every new root (topmost active), the
  // status line, and the failure box (suppressed when unattended). Cancel adds
  // nothing. Returns true when at least one layer was added.
  bool add_files_as_layers_interactive(const QStringList& paths, std::optional<LayerInsertionTarget> drop_target,
                                       const QString& failure_title);
  void import_files_as_layers();
  void import_files_as_layers_with_paths(const QStringList& paths);
  // The local files in a drag or clipboard payload that could become layers;
  // empty while a preview dialog holds the edit lock.
  [[nodiscard]] QStringList supported_layer_drop_paths(const QMimeData* mime_data) const;
  // File paths copied as text (docs/clipboard.md, "File paths copied as text"): opens
  // each one, or with `as_layers` and a document adds them as layers; missing, folder
  // and unsupported paths go to the status line. False when the clipboard text names
  // no path (always on wasm).
  bool paste_clipboard_text_paths(bool as_layers);
  // With no document, Paste and Paste in Place are enabled only while the clipboard
  // text names file paths; a no-op with a document (update_document_action_state).
  void refresh_paste_without_document_state();
  // Whether the clipboard text names file paths, remembered for the clipboard's change
  // number (docs/clipboard.md, "Slow or locked clipboards"): every action-state refresh
  // without a document asks, and each Qt read is a cross-process read of the whole text.
  bool clipboard_text_names_file_paths();
  // SVG post-open pass: renders text layers the Qt-free reader marked
  // kLayerMetadataSvgPendingText through the internal text pipeline and
  // positions them from their baseline point + text-anchor. Defined in
  // main_window.cpp (it needs the text render machinery there).
  void render_pending_svg_text_layers(Document& target);
  void render_pending_af_text_layers(Document& target);
  // GIMP text layers with an outline (kLayerMetadataXcfPendingOutline, docs/xcf-text-layers.md):
  // redraws the text and adds the outline as a Stroke style.
  void render_pending_xcf_text_layers(Document& target);
  // A GIMP file's painted-on text layers (docs/xcf-text-layers.md, "Text layers"): keeps them
  // as pixels, or as one undo step turns them into text or adds text copies, as
  // imports/xcfPaintedTextLayers says or the user picks; `notices` then says what was done.
  // Returns the notes the user's answer covers (empty when no question was shown), which the
  // Import Notes box leaves out.
  QStringList offer_painted_gimp_text_conversion(DocumentSession& target, QStringList& notices);
  // Whether that call would ask (an interactive open, the "ask" setting, painted-on text).
  [[nodiscard]] bool painted_gimp_text_question_pending(const DocumentSession& target) const;
  // PDF post-open passes (same pattern): text layers render through the full text
  // matrix the reader stored (a PDF Tm may rotate or shear a run) with an x-scale
  // correction so a substituted font keeps the authored run width; image layers
  // resample their smart-object source through the placement quad.
  void render_pending_pdf_text_layers(Document& target);
  void render_pending_pdf_image_layers(Document& target);
  // The same pass over every page document of one import at once (docs/pdf-import.md,
  // "Progress"): one "Preparing page image N of M" count over all their pending images, and
  // the decodes of different pages share the bounded worker window. With `stamp_sources`
  // each document that is one original image gets its pass-through fingerprint afterwards
  // (on a worker); a merge stamps its pages itself, from the merged document.
  void render_pending_pdf_image_layers(std::span<Document* const> targets, bool stamp_sources);

  // Text recognition (docs/ocr.md, "Text layers"). The lines of `result` (in the pixels of
  // `source`) as a Pass Through group "Recognized Text" of editable text layers, drawn and
  // placed in `document`'s coordinates and bit depth; hidden for OcrLayerMode::Hidden, with a
  // white "Paper" layer at its bottom for Replace. Not inserted, and no undo step: the caller
  // owns both. Unset when nothing could be drawn. Lives in main_window.cpp with the text
  // metadata writers it needs.
  [[nodiscard]] std::optional<Layer> make_recognized_text_group(Document& document, const ocr::Result& result,
                                                                const OcrSourceImage& source,
                                                                const OcrLayerOptions& options,
                                                                std::string_view engine_id,
                                                                std::string_view language);
  // The style recognized text layers take when the caller names none: the Type tool's font,
  // size, colour and anti-aliasing (main_window_ocr.cpp).
  [[nodiscard]] OcrLayerStyle default_ocr_layer_style() const;
  // Puts `group` into the session's document above `source_layer` (the top of the stack
  // without one), hiding the source for Replace: `source_layer` itself, or every other
  // top-level layer when the whole image was read. The caller has pushed the undo step.
  // Returns the group's id.
  LayerId insert_recognized_text_group(DocumentSession& target, Layer group, std::optional<LayerId> source_layer,
                                       OcrLayerMode mode);
  // The document half of insert_recognized_text_group, for a document that is not a session
  // yet (a page of a PDF import): no panel or canvas is touched.
  static LayerId place_recognized_text_group(Document& doc, Layer group, std::optional<LayerId> source_layer,
                                             OcrLayerMode mode);
  // One recognition over `target`'s document, start to finish: the source pixels, the engine
  // on a worker while this thread waits, and (when the request asks for layers and text was
  // found) the group in the document. `pump` runs about every 15 ms during the wait: it
  // turns the caller's event loop and may request the cancel. `begin_change` runs once,
  // right before the document changes: the caller records its undo step there and returns
  // an error text to stop instead. Returns an error text, empty on success; a cancelled run
  // is a success with `outcome.cancelled` set and nothing changed.
  [[nodiscard]] QString run_text_recognition(DocumentSession& target, const OcrRecognitionRequest& request,
                                             OcrRecognitionOutcome& outcome,
                                             const std::function<void(ocr::Cancel&)>& pump,
                                             const std::function<QString()>& begin_change);

  // One progress dialog carried through the slow steps of an open (docs/pdf-import.md,
  // "Progress"): the page-image pass, the merge into folders or artboards, the pass-through
  // fingerprints and the session's layer rows report through the innermost live one
  // (open_progress_), so the user sees one dialog whose label changes rather than a dialog
  // per step. It appears once the open has waited its delay and never under unattended
  // automation; pump() turns the event loop (no user input) either way.
  class OpenProgress {
   public:
    // The title is `title_format` with `title_name` for %1 (set_progress_dialog_title; an
    // empty name takes the format as it is). `show_after_ms` < 0 takes the default delay
    // (open_progress_delay_ms).
    OpenProgress(MainWindow& window, QString title_format, QString title_name, QString object_name,
                 int show_after_ms = -1);
    ~OpenProgress();
    OpenProgress(const OpenProgress&) = delete;
    OpenProgress& operator=(const OpenProgress&) = delete;
    // Names the step now running; `maximum` 0 shows a busy bar. Shows the dialog when it
    // is due but delivers no events: safe where a half-built session must not see any.
    void set_step(const QString& label, int value, int maximum);
    void pump();
    // pump(), at most once per 32 ms: for loops whose turns are short.
    void pump_throttled();
    [[nodiscard]] bool visible() const;
    // A Cancel button for the step now running (text recognition; every other step runs
    // to its end). While it is on and the dialog is up, pump() delivers input, which the
    // window-modal dialog confines to itself. Turning it on forgets an earlier cancel.
    void set_cancellable(bool cancellable);
    [[nodiscard]] bool cancelled() const;
    // Shows the dialog at the next step instead of after the delay: the step about to run
    // is known to be slow.
    void show_now();

   private:
    // Creates the dialog once it is due and brings its label and range up to date.
    void sync_dialog();
    MainWindow& window_;
    QString title_format_;
    QString title_name_;
    QString object_name_;
    QString label_;
    int value_{0};
    int maximum_{0};
    int show_after_ms_{0};
    QElapsedTimer clock_;
    QElapsedTimer since_pump_;
    std::unique_ptr<QProgressDialog> dialog_;
    OpenProgress* outer_{nullptr};
    bool cancellable_{false};
    bool cancelled_{false};
  };
  OpenProgress* open_progress_{nullptr};
  // What the last open's progress did, whether or not a dialog showed (tests; the dialog
  // is skipped in short and unattended opens).
  struct OpenProgressStats {
    QStringList dialogs;  // object names of the progress dialogs shown
    int pdf_image_passes{0};
    int pdf_images{0};
    int pdf_image_window{0};  // decodes and fingerprints allowed in flight at once
    QStringList steps;  // every label set, in order, consecutive repeats dropped
  };
  OpenProgressStats open_progress_stats_;
  // Milliseconds an open waits before its progress dialog shows (400). Tests set 0 to
  // make the dialog deterministic; a negative value restores the default.
  static void set_open_progress_delay_ms(int delay_ms);
  [[nodiscard]] static int open_progress_delay_ms();
  // How many page-sized tasks (an image decode, a pass-through fingerprint) may run at
  // once: four (half the hardware threads when that is fewer), and fewer when the pages
  // are huge, so the tasks in flight stay within about an eighth of this computer's memory.
  [[nodiscard]] static std::size_t pdf_page_task_window(double largest_page_bytes);
  // Every page of a PDF import once its reader is done: the pending text, then one image
  // pass over all the pages (render_pending_pdf_image_layers). With `merge` the pages'
  // fingerprints are left to merge_imported_pdf_pages.
  void render_imported_pdf_pages(Document& first, std::vector<PdfImportedDocument>& extras, PdfPagesMerge merge);
  // Import PDF's "Recognize text on scanned pages (OCR)" (docs/ocr.md, "Import PDF"): reads
  // every page that has no text layer of its own (a scan, a flattened page) and adds its
  // Recognized Text group, after the pending passes and before a merge. Reports through the
  // open's progress, whose Cancel keeps the pages already done. What happened lands in
  // `notices`. Defined in main_window_ocr.cpp.
  // `answered`, when given, also gets the lines that only say recognition ran as asked (#849).
  void recognize_imported_pdf_pages(Document& first, std::vector<PdfImportedDocument>& extras,
                                    const RecognizeTextChoice& choice, QStringList& notices,
                                    QStringList* answered = nullptr);
  // Reopened Patchy PSDs: layout metrics for the kept text rasters
  // (docs/text-render-calibration-patchy-authored.md).
  void record_text_layout_metrics_for_reopened_text(Document& target);
  void lay_out_raster_less_imported_text(Document& target);
  // The Import PDF dialog's Mode and Bit Depth for one finished page document (pending
  // text and images rendered): Palette converts to Indexed editing (8-bit), otherwise the
  // depth converts. CMYK is session state, applied where the sessions open. Notes about
  // what could not be done land in `notices`, each once.
  void finish_imported_pdf_document(Document& document, PdfImportColorMode mode, BitDepth depth,
                                    QStringList& notices);
  // Indexed editing from the page's own colors (exact when they fit, else median cut to
  // 256), no dither: the non-interactive half of Image > Mode > Indexed. False when the
  // document is not 8-bit or holds Smart Objects. Defined in main_window_palette.cpp.
  bool convert_imported_document_to_palette(Document& document);
  // Further pages of a PDF or multi-page TIFF opened as separate documents. `depth` is
  // the PDF import's Bit Depth (finish_imported_pdf_document); unset (a TIFF) keeps each
  // page as it was read.
  void open_extra_imported_page_sessions(const QString& file_name, std::vector<PdfImportedDocument> pages,
                                         PdfImportColorMode mode, std::optional<BitDepth> depth,
                                         QStringList& notices);
  // Import PDF's Images choice (GitHub issue 777): every image as its own untitled document,
  // the first one active and the rest behind it. Each is marked modified (it exists in no
  // file of its own, so closing asks) and suggests its type in Save As
  // (DocumentSession::save_as_extension). `path` is the PDF, for Recent Files.
  void open_imported_pdf_images(const QString& path, std::vector<PdfImportedImage> images,
                                const QStringList& notices);
  // The Layers and Artboards targets of a multi-page PDF import (GitHub issues 154 and 19):
  // renders every page's pending text and images (one image pass over all the pages), then
  // folds every page into `first` as a "Page N" folder (Layers, only the first visible; a
  // page that is one plain raster layer stays that layer) or a "Page N" artboard on a grid
  // (Artboards, White or Transparent background), and empties `extras`. An artboard page
  // that is one original image keeps it for export (DocumentMetadata::pdf_page_source_pages);
  // those fingerprints are taken on workers while the open's progress keeps painting.
  void merge_imported_pdf_pages(Document& first, const QString& first_title, std::vector<PdfImportedDocument>& extras,
                                PdfPagesMerge merge, bool white_background);
  // Reloads the session's file from disk in place (tab position, float window,
  // and session identity survive; undo history and unsaved changes do not).
  void reopen_document_session(DocumentSession& target_session);
  // Rename File on the document tab menu (docs/document-tabs.md): asks for a new name
  // and renames the session's file on disk in its folder, never over another file.
  // Unsaved edits stay unsaved; the next Save writes to the new name.
  void rename_document_file(std::int64_t session_id);
  // After the file at `old_path` became `new_path`: every session on that file takes
  // the new path and title, plus recent files, the recovery sidecar and the titles.
  void adopt_renamed_document_path(const QString& old_path, const QString& new_path);
  void import_from_scanner();
  void finish_scanner_import(ScannerAcquireResult result, bool delete_after);
  // File > Import > Photocopy: scan, then print at actual size via run_photocopy_dialog.
  // The scan is a throwaway (never added as a document session), like a copier.
  void photocopy_from_scanner();
  void finish_photocopy_scan(ScannerAcquireResult result, bool delete_after);
  // File > Import > Scan and Divide Photos: scan, detect the photos on the
  // platen, and open (or save) each one separately. The scan itself is a
  // throwaway, never a session (the photocopy precedent).
  void import_and_divide_from_scanner();
  // File > Import > Scan a Book to PDF (docs/book-scan.md).
  void import_scan_book_pdf();
  // Returns true when the batch finished and the user asked to scan another
  // (the caller loops back into acquisition).
  bool finish_divide_scanner_import(ScannerAcquireResult result, bool delete_after);
  // Image > Divide Scanned Photos: the same flow on the current document's
  // flattened composite (the phone-photo case). Never modifies the source.
  void divide_current_document_photos();
  // Returns true when the flow produced output (opened documents or saved
  // files); false on any cancel or failure along the way.
  bool run_divide_photos_flow(std::shared_ptr<const PixelBuffer> source,
                              DocumentPrintSettings print_settings);
  // Writes the photos as numbered files (prefix + zero-padded index + "." +
  // extension) into folder. Add mode skips to the next free index per file;
  // Overwrite mode numbers from 001 and asks once (naming the first colliding
  // file) before writing anything. Saves use per-format defaults with the
  // export scale forced to 1x; a progress dialog covers the loop. Returns the
  // written absolute paths in order, nullopt on decline, cancel, or failure.
  std::optional<QStringList> save_divided_photos_to_folder(
      const std::vector<PixelBuffer>& photos, const DocumentPrintSettings& print_settings,
      const QString& folder, const QString& prefix, const QString& extension,
      DividePhotosExistingFiles existing_files);
  void import_sprite_sheet();
  // Every finished file export's tail: the status message, the export-done theme event, and
  // the reveal in the file manager when `reveal` is set (main_window_files.cpp).
  void finish_file_export(const QString& status_message, bool reveal = false, const QString& reveal_path = {},
                          bool reveal_is_file = true);
  void export_sprite_sheet();
  void import_image_sequence();
  void export_image_sequence();
  void export_animated_gif();
  void export_animated_webp();
  void export_animated_png();
  void set_tile_preview_visible(bool visible, QAction* toggle_action);
  void toggle_animation_preview_window();
  bool accept_open_file_drag(QDropEvent* event);
  // place_target_session_id: the document whose canvas took the drop while canvas drops
  // place smart objects (handle_canvas_file_drop_event); every other drop leaves it unset.
  bool open_dropped_files(QDropEvent* event, std::optional<std::int64_t> place_target_session_id = std::nullopt);
  // The event filter's share of a file drag over a session canvas (tab page or float):
  // takes it only while Preferences sets canvas drops to place smart objects, so the
  // drop knows its document. Otherwise the drag reaches the window handlers as before.
  bool handle_canvas_file_drop_event(QObject* watched, QEvent* event);
  // Browser drops on wasm: the page-side glue reads the dropped files and
  // reports them here one MEMFS path at a time (Qt's own drag-drop path never
  // fires for external files there). Unused on desktop builds.
  void handle_web_file_drop(const QString& path);
  // Status-bar summary for a font/zip drop (both the desktop and wasm paths).
  void show_user_font_drop_result(const user_fonts::AddFontsResult& result);
  // Fonts were registered: layers that missed one lose their mark, and the options bar reads the
  // selected layer's font again.
  void refresh_after_fonts_added();
  bool save_document();
  bool save_document_as();
  // How a save to a path may interact with the user and the session. An aggregate with
  // no member initializers on purpose: `{}` value-initializes every flag to false, and a
  // default member initializer here would need the enclosing class complete at the
  // default argument below (Clang rejects that).
  struct SaveToPathPolicy {
    // The caller already ran confirm_flatten_layers_for_save() for this save, so the
    // layers-will-be-flattened prompt is skipped (never pass true without asking first).
    bool flatten_confirmed;
    // A script decided: the saved-channels and Aseprite fill-opacity data-loss prompts are
    // skipped, and the save never rewrites the persisted saveOptions defaults or the
    // remembered save directory (a script's choices are its own, not the user's).
    bool scripted;
    // Write a copy (doc.exportAs): the session's path, title, modified state and remembered
    // per-session options stay untouched for every format, the way a flattened copy of a
    // layered document already behaves.
    bool export_copy;
  };
  bool save_document_to_path(QString path, std::optional<ImageSaveOptions> image_options = std::nullopt,
                             SaveToPathPolicy policy = {});
  // extension picks the wording: SVG keeps vector shapes and only bakes the
  // rest, so its copy-save warning must not claim everything flattens.
  bool confirm_flatten_layers_for_save(const QString& extension = {});
  // PDF's replacement for that prompt on a layered document: flatten to one image or
  // keep layers as editable objects (true), answered by the saveOptions/pdfLayerPolicy
  // preference when set, else by a dialog. nullopt = cancelled.
  // allow_prompt false (scripted/CLI/already-confirmed saves) answers from the
  // preference alone and never shows the question.
  std::optional<bool> resolve_pdf_layer_choice(bool for_export, bool allow_prompt);
  // PDF Options (run_pdf_options_dialog, docs/pdf.md) for the active document, after the
  // file name is chosen: Save As and Export Flat Image page the active document
  // only; `export_pages` (File > Export > Multi-Page PDF) also offers the open documents.
  // nullopt = cancelled.
  std::optional<MultiPagePdfExportChoice> prompt_pdf_options(bool export_pages);
  // The Saving dialog around a writer (docs/file-formats-saving.md, "Save progress"): appears
  // when a save runs past kSaveProgressDelayMs, names the step (compositing, layer or
  // artboard N of M, page N of M, writing), and blocks input while it runs. `on_worker`
  // runs `write` on a worker thread (it must read only its own snapshot); otherwise the
  // writer's reports pump the dialog. Never shows when !show_progress or unattended.
  void run_save_write(const QString& path, bool on_worker, bool show_progress,
                      const std::function<void(SaveProgress&)>& write);
  void export_flat_image();
  // File > Export for Web (docs/web-export.md): the live-preview dialog, then the file name.
  // `opening` (Layers as Animated GIF, WebP, PNG) presets the format and its animation.
  void export_for_web();
  void export_for_web(const WebExportOpening* opening);
  void export_multipage_pdf();
  // File > Export Documents to Folder: the checked open documents as numbered
  // flattened image files (the document-level sibling of export_image_sequence).
  void export_documents_to_folder();
  // Writes each listed session's flattened composite as prefix + zero-padded
  // number + "." + extension into folder. Add mode takes the next free index per
  // file; Overwrite mode numbers from naming.start and asks once (naming the first
  // colliding file) before writing anything. Per-format remembered defaults with
  // the export scale pinned to 1x; a cancellable progress dialog covers the loop
  // (files already written stay). Returns the written absolute paths in order,
  // nullopt on decline, cancel, or failure.
  std::optional<QStringList> export_document_sessions_to_folder(const std::vector<std::int64_t>& session_ids,
                                                                const QString& folder, const QString& extension,
                                                                const ImageSequenceNaming& naming,
                                                                ExportDocumentsExistingFiles existing_files);
  // File > Export > Artboards to Files: the export-to-folder dialog over the active
  // document's artboards; each file is document_for_artboard's page, named
  // prefix + artboard name.
  void export_artboards_to_files();
  // A format the export-to-folder dialogs offer (export_documents_format_choices).
  [[nodiscard]] static bool export_documents_format_supported(const QString& extension);
  std::optional<QStringList> export_artboards_to_folder(const Document& source,
                                                        const std::vector<LayerId>& artboard_ids,
                                                        const QString& folder, const QString& extension,
                                                        const ImageSequenceNaming& naming,
                                                        ExportDocumentsExistingFiles existing_files,
                                                        QString* script_error = nullptr);
  // The shared writer: `pages` in order, numbered (naming) or, with
  // naming.use_layer_names, named from `base_names`. `title` heads its prompts. With
  // `script_error` (doc.exportArtboards) it shows nothing: Overwrite overwrites, the PDF
  // layer choice is the remembered one, and a failure's text lands there.
  std::optional<QStringList> export_page_documents_to_folder(const std::vector<const Document*>& pages,
                                                             const std::vector<QString>& base_names,
                                                             const QString& folder, const QString& extension,
                                                             const ImageSequenceNaming& naming,
                                                             ExportDocumentsExistingFiles existing_files,
                                                             const QString& title, QString* script_error = nullptr);
  void page_setup();
  void print_document();
  // hotkey_search prefills the Hotkeys page's search field (used with PreferencesPage::Hotkeys).
  void show_preferences(PreferencesPage page = PreferencesPage::Last, const QString& hotkey_search = QString());
  // Re-applies the whole UI for a new color scheme, live. Connected to
  // ThemeManager::color_scheme_changed; see main_window_theme.cpp for the order
  // the steps have to run in.
  void apply_color_scheme();
  // Theme events, effects, scripts and their UI (main_window_theme_extras.cpp;
  // docs/theme-files-scripts.md, "Theme scripts"): the effects overlay above the document area,
  // the theme menu right of Help, the trust prompt, splash, status, cursors and panel
  // backgrounds the theme script host asks for.
  void install_theme_extras();
  void rebuild_theme_menu();
  void refresh_theme_cursors();
  void show_theme_splash(const QImage& image, int milliseconds);
  void ask_theme_script_trust();
  // The trust prompt, shared by theme selection and Import: true when the user allows
  // the theme's scripts.
  static bool confirm_theme_scripts(QWidget* parent, const QString& theme_name);
  // Preferences > Colors and Themes (main_window_preferences_themes.cpp): builds the
  // page into `layout`; the themes themselves are read by the returned populate.
  PreferencesThemesPage build_preferences_themes_page(QDialog& dialog, QVBoxLayout* layout,
                                                      const std::function<void(QFrame*)>& configure_panel);
  // Resizes the tool palette for a toolbar icon size factor (toolbar_icon_size_factor).
  void apply_tool_palette_factor(double factor);
  // Shows the footer rows (color well, Quick Mask, screen mode) the customization keeps.
  void apply_tool_palette_footer_rows();
  void new_guide_dialog();
  // View > Show > Show Extras Options (GitHub issue 420): stores and applies the choice.
  void view_extras_options_dialog();
  void painted_pixel_outline_options_dialog();
  void new_guide_layout_dialog();
  void clear_guides();
  void clear_selected_guides();
  void set_ruler_unit_preference(MeasurementUnit unit);
  // The ruler unit as the display unit of the pixel-native dimension fields
  // (docs/resolution-units.md): transform X/Y, the shape W/H readouts, stroke
  // width and line weight. `register_ruler_unit_field` enrolls a field (its own
  // context provider stays); `apply_ruler_unit_to_fields` resets every enrolled
  // field to the preference (a right-click unit pick is a per-field override that
  // lasts until the next preference change); `refresh_ruler_unit_field_metrics`
  // recomputes their steps when the active document, and so the PPI, changes.
  void register_ruler_unit_field(UnitSpinBox* spin);
  void apply_ruler_unit_to_fields();
  void refresh_ruler_unit_field_metrics();
  // The document PPI (300 without a document) and, per axis, the document extent
  // as the Percent basis, for fields that convert typed units.
  [[nodiscard]] UnitConversionContext document_unit_context(bool horizontal) const;
  [[nodiscard]] UnitSpinBox::ContextProvider document_unit_context_provider(bool horizontal) const;
  // A snapshot for modal dialogs that build their own dimension fields;
  // `dialog_field_units` adds the unit-menu callback (a pick there sets the ruler
  // unit preference, like a pick on a live field).
  [[nodiscard]] DocumentFieldUnits document_field_units() const;
  [[nodiscard]] DocumentFieldUnits dialog_field_units();
  // The pasteboard color behind every document (nullopt = the theme's canvas_backdrop),
  // chosen from the backdrop's right-click menu and persisted as view/canvasBackdropColor.
  void set_canvas_backdrop_color_preference(std::optional<QColor> color);
  void choose_custom_canvas_backdrop_color();
  void apply_canvas_aid_settings(CanvasWidget* canvas) const;
  void refresh_vector_preview_action();
  // Rebuilds the canvas proof view (View > Proof > Proof Colors / Gamut Warning, docs/cmyk.md)
  // from the two toggles, each session's CMYK Proof mode and the working CMYK space, and
  // hands each canvas its transform. announce_view shows the View toggles' status line.
  void refresh_proof_display(bool announce_view = true);
  // Image > Mode > CMYK Proof for the active document (docs/cmyk.md). Turning it on from
  // Indexed converts to RGB first (with that command's prompt).
  void set_document_cmyk_proof(bool enabled);
  // The same for any session, without prompts: empty on success, else why it was refused
  // (palette mode, or no CMYK profile). Shared with the scripting API's doc.cmykProof.
  [[nodiscard]] QString set_session_cmyk_proof(DocumentSession& session, bool enabled);
  // Checks RGB Color / CMYK Proof / Indexed for the active document.
  void refresh_image_mode_actions();
  // Explains a CMYK Proof save to JPEG, TIFF or PDF and offers its black-ink option,
  // unless the user turned the notice off. False on Cancel.
  bool confirm_cmyk_proof_save(const QString& extension, ImageSaveOptions& options);
  // A CMYK JPEG or TIFF opens in CMYK Proof when the working space has a profile, so a
  // save writes CMYK again. True when the mode came on.
  bool open_cmyk_source_in_proof_mode(DocumentSession& session);
  // After an interactive open put a CMYK file in CMYK Proof: the one place that says which
  // profile converted it, whether that differs from the working profile, which saves write
  // CMYK, and that Patchy edits in RGB so colors and ink numbers can differ slightly from a
  // true CMYK editor. Shown until "Don't show this again" (imports/cmykProofOpenNotice, also
  // in Preferences). Never for scripted or unattended opens. With the notice turned off,
  // Import Notes says none of it either.
  void show_cmyk_proof_open_notice(const CmykProofOpenNotice& notice);
  // Whether an open is scripted or unattended, so the notice above cannot show.
  [[nodiscard]] bool cmyk_open_notice_is_automated() const;
  void apply_pen_input_settings(CanvasWidget* canvas) const;
  void load_pen_input_settings();
  void save_pen_input_settings() const;
  void activate_tool(CanvasTool tool);
  void handle_pen_button_action(PenButtonAction action);
  void load_view_settings();
  void save_view_settings() const;
  // Scripting (main_window_scripting.cpp): the File > Scripts submenu, the
  // Script Manager dialog, and the folder scan feeding both.
  void open_script_editor();
  void rebuild_scripts_menu();
  void run_script_from_menu(const QString& path);
  // Right-click on a File > Scripts entry: the Script Manager's script actions (run,
  // edit, show in folder, command line, hotkey, icon, revert) for that entry.
  void show_script_context_menu(QMenu* menu, const QPoint& position);
  void browse_user_scripts_folder();
  // The shared tail of both installs: inspect, confirm, write, rescan.
  QString install_script_bytes(const QByteArray& bytes, const QString& name_hint, const QString& source);
  // Legacy Photoshop plug-ins (main_window_plugins.cpp, docs/plugins.md). A
  // scan is a pure file read of each plug-in's property list; running one goes
  // through the out-of-process host.
  struct LegacyPluginEntry {
    std::string identifier;  // legacy.photoshop.<file stem>, the persisted form
    QString path;            // absolute
    LegacyPhotoshopPluginProbe probe;
  };
  enum class LegacyPluginApplyStatus { Applied, NoChange, Cancelled, Error };
  // Plugins menu / About dialog: create the plug-ins folder (with its README) and
  // show it in the file manager.
  void open_legacy_plugins_folder();
  // The automatic folders, the remembered user folders, and (developer builds)
  // the committed test plug-ins next to the binary.
  [[nodiscard]] static QStringList legacy_plugin_scan_roots();
  // Rebuilds legacy_plugins_ and the menu from the scan roots synchronously
  // (scripts, tests, Preferences); `report` gets one line per file found.
  void rescan_legacy_plugin_folders(QStringList* report = nullptr);
  // The same scan on a worker thread: startup and the Rescan command use it so a
  // folder full of plug-ins never blocks the UI. `announce` posts a status-bar
  // summary when it finishes. A scan requested while one runs queues a rerun.
  void start_legacy_plugin_scan(bool announce);
  bool register_legacy_plugin_path(const QString& path, QStringList* report = nullptr, bool rebuild_menu = true);
  [[nodiscard]] const LegacyPluginEntry* find_legacy_plugin(std::string_view identifier) const noexcept;
  void rebuild_legacy_plugins_menu();
  // The menu path; `show_dialog` false repeats the plug-in with its last
  // settings (Plugins > Repeat).
  void run_legacy_plugin(QString identifier, bool show_dialog = true);
  // Plugins > Repeat Last Plug-in / Last Plug-in Settings...: the plug-in that
  // last completed a run this session.
  void run_last_legacy_plugin(bool show_dialog);
  void update_legacy_plugin_repeat_actions();
  // Runs `entry` on `layer_id` of `session`, limited to the session's selection.
  // `before_write` runs once, right before the layer is modified (the menu path
  // pushes its undo snapshot there; the script host has its own).
  // `capture_dialog_path` (optional PNG path) saves an image of the plug-in's own
  // dialog while it is up (docs/plugins.md, the README screenshot);
  // `auto_accept_dialogs` answers whatever dialog appears (unattended runs and
  // scripts that asked for no dialog); the menu never sets it.
  LegacyPluginApplyStatus apply_legacy_plugin(DocumentSession& session, LayerId layer_id,
                                              const LegacyPluginEntry& entry, bool show_dialog,
                                              const std::function<void()>& before_write, QString* error,
                                              const QString& capture_dialog_path = QString(),
                                              bool auto_accept_dialogs = false);
  // Adds one probed file to legacy_plugins_ (identifier, plugin_host_ entry);
  // returns whether it is runnable. Shared by the sync and async scans.
  bool add_legacy_plugin_entry(const QString& path, LegacyPhotoshopPluginProbe probe, QStringList* report);
  void finish_legacy_plugin_scan(int generation,
                                 std::vector<std::pair<QString, LegacyPhotoshopPluginProbe>> probes);
  // GEGL filters from Patchy's own GEGL (main_window_gegl_filters.cpp, docs/gegl-filters.md):
  // a scan through patchy-gegl-host fills Filter > GEGL Filters, and apply_filter runs
  // "gegl.*" ids from their own registry.
  void start_gegl_filter_scan();
  // The same scan on the calling thread (scripts, tests, offscreen runs).
  void ensure_gegl_filters_scanned();
  void finish_gegl_filter_scan(int generation, std::shared_ptr<GeglFilterScanResult> result);
  void rebuild_gegl_filters_menu();
  // Rebuilds now, or once no popup is open when one is.
  void rebuild_gegl_filters_menu_when_closed();
  // The GEGL registry for a "gegl." id; null for any other id or before a scan.
  [[nodiscard]] std::shared_ptr<const FilterRegistry> gegl_filter_registry_for(const QString& identifier) const;
  // A GEGL filter's dialog credits GEGL (docs/gegl-filters.md, "Credit"); other ids are left alone.
  void add_gegl_filter_credit(const QString& identifier, FilterDialogSpec& spec) const;
  void cut_selection();
  void copy_selection();
  void copy_merged();
  // Copy Image to Clipboard (the document tab menu and Edit): the whole canvas of that
  // document as all its visible layers show it, whatever is selected, as Copy Merged
  // without a selection would copy it. The document need not be the active one, and
  // nothing about the active document, tool or selection changes (docs/document-tabs.md).
  void copy_document_image_to_clipboard(std::int64_t session_id);
  // The shared end of Copy Merged and Copy Image to Clipboard: composites `copy_rect` of
  // the session's document, cuts it to `selection_canvas`'s selection when one is given,
  // and puts it on Patchy's clipboard and the system's. False, with nothing changed, when
  // no pixel in it is visible.
  bool copy_composite_to_clipboard(DocumentSession& source, Rect copy_rect, const CanvasWidget* selection_canvas);
  // Copy's work after the picker and Palette routing; false when nothing reached the
  // clipboard (a marquee over transparent pixels keeps the previous clipboard, as in
  // Photoshop). `cutting` only picks the refusal's wording.
  bool copy_selected_pixels(bool cutting);
  // "Could not complete the <command> command because the selected area is empty.": a
  // warning box, or a status error when unattended.
  void report_empty_copy_area(const QString& title, const QString& text);
  void paste_clipboard(bool in_place = false);
  // Where copied pixels of `size` land in the document, and the row they go above
  // (docs/tools.md, "Clipboard pixel placement").
  struct ClipboardPlacement {
    QPoint origin;
    std::optional<LayerId> anchor_id;
    // Set: the root, right above that artboard, whatever `anchor_id` says.
    std::optional<LayerId> root_anchor;
  };
  [[nodiscard]] ClipboardPlacement place_clipboard_pixels(QSize size, std::optional<QPoint> source_origin,
                                                          std::optional<LayerId> anchor_id, bool in_place);
  // A picture that fills a layer mask (main_window_layer_mask_fill.cpp, GitHub issue 893,
  // docs/layer-mask-fill.md): color pixels with their top-left in document coordinates.
  struct MaskPicture {
    PixelBuffer pixels;
    QPoint origin;
  };
  // The layer whose raster mask is the edit target, which Paste then fills.
  [[nodiscard]] std::optional<LayerId> paste_layer_mask_target() const;
  // An empty document like the open one (size, depth, light, and the stores its layers
  // refer to) to draw layers by themselves on.
  [[nodiscard]] Document mask_picture_scratch() const;
  // The layers by themselves as they look on `scratch`; hidden ones too when none is shown.
  // Nothing when they paint nothing inside the canvas (an adjustment or an empty layer).
  [[nodiscard]] static std::optional<MaskPicture> render_mask_picture(Document scratch,
                                                                      const std::vector<Layer>& layers_top_to_bottom);
  // Fills the layer's raster mask as one undo step, within the selection when asked. False,
  // with the reason shown and nothing changed, for a locked layer or a picture that is absent.
  bool fill_layer_mask(LayerId mask_layer_id, const std::optional<MaskPicture>& picture, bool within_selection,
                       const QString& undo_label);
  void paste_into_layer_mask(LayerId mask_layer_id, const std::optional<MaskPicture>& picture);
  // A layer dropped on another layer's mask thumbnail.
  void fill_layer_mask_from_layer(LayerId source_layer_id, LayerId mask_layer_id);
  void clear_system_clipboard();
  void set_system_clipboard_image(const QImage& image);
  // The copied layers composited by themselves and cropped to their painted
  // pixels: what a whole-layer copy hands other programs (GitHub issue 116).
  [[nodiscard]] QImage render_layers_for_system_clipboard(const std::vector<Layer>& layers_top_to_bottom);
  // Puts arbitrary mime data (Copy as SVG) on the system clipboard and drops
  // the internal layer clipboard so Paste reads the system data.
  void set_system_clipboard_mime(QMimeData* mime);
  // Edit > Copy as SVG: the selected layers as image/svg+xml plus text.
  void copy_as_svg();
  // Layer > Export > Copy CSS (GitHub issue 688): the selected layers as CSS classes, as text.
  void copy_as_css();
  // Layer > New > Ungroup Layers (docs/vector-commands-shapes.md).
  void ungroup_selected_layers();
  void clear_internal_clipboard_on_external_change();
  void transform_active_layer_dialog();
  // Select > Transform Selection (GitHub issue 323; CanvasWidget::begin_transform_selection).
  void transform_selection();
  // Canvas right-click menus for sessions (GitHub issue 323; docs/tools.md, "Canvas
  // right-click menu"): built from existing commands and Patchy's own names.
  void create_canvas_session_context_actions();
  QList<QAction*> transform_session_context_actions();
  QList<QAction*> crop_context_actions();
  void warp_transform_active_layer();
  // Edit > Transform > Skew/Distort/Perspective (GitHub issue 225).
  void transform_active_layer_mode(TransformDistortMode mode);
  // Checks the session bar's button for the open session's transform type.
  void sync_transform_type_buttons();
  void add_text_at(QPoint document_point, QRect requested_text_box = {}, bool show_editor = true,
                   std::optional<patchy::VectorPath> requested_area = std::nullopt,
                   std::optional<LayerId> target_text_layer = std::nullopt,
                   std::optional<patchy::TextPathFrame> requested_path = std::nullopt);
  void set_text_editor_area(QTextEdit& editor, const std::optional<patchy::VectorPath>& document_area);
  void set_text_editor_path(QTextEdit& editor, const std::optional<patchy::TextPathFrame>& document_frame);
  void edit_text_layer(LayerId id);
  void cancel_text_editor(QTextEdit* editor, std::optional<LayerId> layer_id);
  void commit_text_editor(QTextEdit* editor, QPoint document_point, std::optional<LayerId> layer_id);
  struct TextEditorCommitRender;
  [[nodiscard]] std::optional<TextEditorCommitRender> render_text_editor_commit(QTextEdit& editor,
                                                                                QPoint document_point,
                                                                                std::optional<LayerId> layer_id);
  struct TextEditorPreviewRender;
  [[nodiscard]] TextEditorPreviewRender render_text_editor_preview(QTextEdit& editor,
                                                                   const QTextDocument& document_text,
                                                                   const Layer* source);
  // The font or style the pointer is over in the options bar's open list, shown on the canvas
  // (GitHub issue 887; main_window_text_list_preview.cpp, docs/font-canvas-preview.md). Nothing
  // here changes the document, the open session or the options bar.
  struct TextEntryPixels {
    PixelBuffer pixels;
    Rect bounds;
  };
  struct TextListPreview;
  [[nodiscard]] std::unique_ptr<QTextEdit> copy_text_editor_for_preview(const QTextEdit& source) const;
  [[nodiscard]] std::unique_ptr<QTextEdit> copy_text_layer_session(LayerId id, QHash<QString, QString> fonts);
  [[nodiscard]] std::optional<TextEntryPixels> preview_text_session_edit(
      const QTextEdit& session_editor, const Layer* source, const std::function<void(QTextEdit&)>& edit);
  [[nodiscard]] std::optional<TextEntryPixels> preview_text_layer_edit(
      const QTextEdit& layer_session, LayerId id, const std::function<void(QTextEdit&)>& edit);
  void connect_text_list_previews();
  void set_previews_fonts_on_canvas(bool enabled);
  [[nodiscard]] QString font_list_sample_text() const;
  void disconnect_text_list_previews();  // the destructor's
  // `entry` is a family of the font list or a face of the style list; nullopt shows the text as
  // it is.
  void preview_text_list_entry(bool style, std::optional<QString> entry);
  void run_text_list_preview();
  [[nodiscard]] bool prepare_text_list_preview();
  [[nodiscard]] bool text_list_entry_is_current(bool style, const QString& entry) const;
  void show_text_editor_controls(QTextEdit& editor, bool shown);
  void show_text_list_preview(std::shared_ptr<const Document> preview);
  void end_text_list_preview();
  void settle_text_list_pick();
  bool commit_active_text_editor();
  bool cancel_active_text_editor();
  void finish_active_text_editor();
  // Appends `suffix` to every text layer by driving a real inline-editor session per
  // layer (add_text_at on the active layer -> insert at end -> commit), so each raster
  // re-renders through the normal commit pipeline. Returns the number of layers
  // mutated; pixel-locked text layers are skipped. CLI automation only (run_cli_export).
  int cli_append_text_to_text_layers(const QString& suffix);
  // Runs a catalog filter on the active layer and selection. With `repeat` (Filter >
  // Last Filter) its settings are used as they are and no dialog opens.
  void apply_filter(const QString& identifier, const FilterInvocation* repeat = nullptr);
  // Filter > Last Filter (docs/filters.md): runs the filter that last completed again with
  // the same settings, on the active layer and selection, without a dialog.
  void apply_last_filter();
  void update_last_filter_action();
  // Applies Auto Tone, Auto Contrast, and Auto Color as one recipe pass and a
  // single undo step, with no settings dialog.
  void auto_all_adjustments();
  // Text and shape layers re-render their pixels from their source data, so a
  // destructive pixel edit would silently vanish on the next text/shape edit.
  // Prompts to convert to a smart object (when offered) or rasterize first. An adjustment
  // layer Patchy only keeps is refused: Photoshop never shows pixels put on one.
  // Returns true when the layer is ready for the edit; callers must re-find the
  // layer because it may have been rasterized or replaced by a smart object.
  bool prompt_rasterize_procedural_layer(LayerId layer_id, const QString& operation_name,
                                         bool offer_convert_to_smart_object);
  void liquify_dialog();
  // Filter > Perspective Planes... (docs/perspective-planes.md).
  void perspective_planes_dialog();
  struct PerspectiveLayerInput {
    PixelBuffer pixels;  // straight RGBA8 (a 16-bit layer narrowed for the workspace)
    Rect bounds{};
    bool can_write_onto_layer{false};
  };
  [[nodiscard]] std::optional<PerspectiveLayerInput> perspective_layer_input(LayerId layer_id) const;
  // The visible layers under and over `layer_id`, each composited to straight RGBA8
  // (document-sized; empty for none): what Perspective Planes draws behind the layer and
  // what its Clone Sample choice reads.
  struct PerspectiveSampleContext {
    PixelBuffer below;
    PixelBuffer above;
  };
  [[nodiscard]] PerspectiveSampleContext perspective_sample_context(LayerId layer_id) const;
  // Writes perspective edits (straight RGBA8 at document `edits.second`) as one undo step: onto
  // the layer when asked and possible, else onto a new layer above it. `lifted_layer` (Place
  // Layer; document-sized RGBA8) replaces the layer's own canvas pixels first. Returns the
  // written layer, or nullopt when nothing changed.
  std::optional<LayerId> apply_perspective_edits(LayerId layer_id, std::optional<std::pair<PixelBuffer, Rect>> edits,
                                                 const PixelBuffer* lifted_layer, bool onto_layer,
                                                 const QString& undo_label, bool record_history = true);
  void camera_raw_filter_dialog();
  void convert_for_smart_filters();
  void gaussian_smart_filter_dialog(
      LayerId layer_id,
      std::optional<std::size_t> execution_index = std::nullopt);
  void high_pass_smart_filter_dialog(
      LayerId layer_id,
      std::optional<std::size_t> execution_index = std::nullopt);
  void median_smart_filter_dialog(
      LayerId layer_id,
      std::optional<std::size_t> execution_index = std::nullopt);
  void dust_and_scratches_smart_filter_dialog(
      LayerId layer_id,
      std::optional<std::size_t> execution_index = std::nullopt);
  void surface_blur_smart_filter_dialog(
      LayerId layer_id,
      std::optional<std::size_t> execution_index = std::nullopt);
  void unsharp_mask_smart_filter_dialog(
      LayerId layer_id,
      std::optional<std::size_t> execution_index = std::nullopt);
  void motion_blur_smart_filter_dialog(
      LayerId layer_id,
      std::optional<std::size_t> execution_index = std::nullopt);
  void plastic_wrap_smart_filter_dialog(
      LayerId layer_id,
      std::optional<std::size_t> execution_index = std::nullopt);
  void editable_smart_filter_dialog(
      LayerId layer_id, SmartFilterKind kind,
      std::optional<std::size_t> execution_index = std::nullopt);
  void edit_smart_filter(LayerId layer_id, std::size_t execution_index);
  void set_smart_filter_stack_enabled(LayerId layer_id, bool enabled);
  void set_smart_filter_enabled(LayerId layer_id, std::size_t execution_index,
                                bool enabled);
  void set_smart_filter_mask_enabled(LayerId layer_id, bool enabled);
  enum class SmartFilterCacheEdit {
    Preserve,
    Rebuild,
    ReplaceMask
  };
  bool commit_smart_filter_stack_edit(
      LayerId layer_id, std::optional<SmartFilterStack> candidate,
      std::vector<std::optional<std::size_t>> entry_sources,
      const QString& undo_text, const QString& status_text,
      SmartFilterCacheEdit cache_edit = SmartFilterCacheEdit::Preserve);
  // before_mutation, when set, runs instead of the undo snapshot right before the
  // document changes (a script run's snapshot); false abandons the edit. An empty
  // status_text leaves the status bar alone.
  bool commit_smart_filter_stack_edit(
      DocumentSession& target_session, CanvasWidget* target_canvas,
      LayerId layer_id, std::optional<SmartFilterStack> candidate,
      std::vector<std::optional<std::size_t>> entry_sources,
      const QString& undo_text, const QString& status_text,
      SmartFilterCacheEdit cache_edit,
      const std::function<bool()>& before_mutation = {});
  [[nodiscard]] bool commit_smart_filter_mask_edit(
      CanvasWidget* source_canvas, LayerId layer_id, QString undo_text,
      PixelBuffer pixels);
  void duplicate_smart_filter(LayerId layer_id,
                              std::size_t execution_index);
  void move_smart_filter(LayerId layer_id, std::size_t execution_index,
                         int visual_direction);
  void delete_smart_filter(LayerId layer_id, std::size_t execution_index);
  void delete_smart_filter_stack(LayerId layer_id);
  // With `repeat` (Filter > Last Filter) the Look is applied without opening the gallery.
  void visual_filter_gallery_dialog(const FilterRecipe* repeat = nullptr);
  // The G'MIC Filter Library (main_window_gmic.cpp, docs/gmic.md).
  void gmic_filter_library_dialog();
  // The active layer when a G'MIC filter may run on it; otherwise reports why not.
  [[nodiscard]] std::optional<LayerId> gmic_target_layer(const QString& operation_name);
  // Runs one command on a worker under a cancellable progress box.
  [[nodiscard]] GmicRenderResult render_gmic_with_progress(const QString& name, const GmicRunInput& input,
                                                           const std::function<bool()>& keep_running = {});
  // Reports a failed run, or writes a finished one into the document as one undo step: the
  // changed layers' new pixels plus any layers the filter added. `active` stays active.
  bool commit_gmic_render(LayerId active, const QString& name, GmicRenderResult& render);
  void populate_new_adjustment_layer_menu(QMenu* menu, const QString& object_name_prefix = {});
  void new_levels_adjustment_layer();
  void levels_dialog();
  void apply_levels_adjustment(const LevelsSettings& settings, bool allow_identity = false);
  void new_curves_adjustment_layer();
  void curves_dialog();
  void apply_curves_adjustment(const CurvesAdjustment& curves, bool allow_identity = false);
  void new_hue_saturation_adjustment_layer();
  void hue_saturation_dialog();
  void apply_hue_saturation_adjustment(const HueSaturationSettings& hue_saturation, bool allow_identity = false);
  void new_color_balance_adjustment_layer();
  void color_balance_dialog();
  void apply_color_balance_adjustment(const ColorBalanceSettings& color_balance, bool allow_identity = false);
  // Image > Adjustments for the kinds that otherwise exist only as adjustment layers (#528):
  // each opens that kind's adjustment-layer dialog, previews on the active pixel layer and
  // applies the layer's transfer as one undo step (direct_adjustment_dialog).
  void black_white_dialog();
  void brightness_contrast_dialog();
  void vibrance_dialog();
  void exposure_dialog();
  void channel_mixer_dialog();
  void photo_filter_dialog();
  void gradient_map_dialog();
  void selective_color_dialog();
  void color_lookup_dialog();
  void clarity_dialog();
  void grain_dialog();
  // `request` runs the dialog with a preview callback taking the live settings and the layer's
  // original pixels, and returns the accepted settings, or nullopt on Cancel.
  using DirectAdjustmentPreview = std::function<void(bool, const AdjustmentSettings&)>;
  void direct_adjustment_dialog(
      const QString& display_name,
      const std::function<std::optional<AdjustmentSettings>(const DirectAdjustmentPreview&, const PixelBuffer&)>&
          request);
  void new_invert_adjustment_layer();
  void new_posterize_adjustment_layer();
  void apply_posterize_adjustment(const PosterizeSettings& settings, bool allow_identity = false);
  void new_threshold_adjustment_layer();
  void new_channel_mixer_adjustment_layer();
  void new_photo_filter_adjustment_layer();
  void new_gradient_map_adjustment_layer();
  void new_black_white_adjustment_layer();
  void new_color_lookup_adjustment_layer();
  void new_selective_color_adjustment_layer();
  void new_vibrance_adjustment_layer();
  void new_clarity_adjustment_layer();
  void new_grain_adjustment_layer();
  void apply_threshold_adjustment(const ThresholdSettings& settings, bool allow_identity = false);
  void new_exposure_adjustment_layer();
  void apply_exposure_adjustment(const ExposureSettings& settings, bool allow_identity = false);
  void new_brightness_contrast_adjustment_layer();
  void apply_brightness_contrast_adjustment(const BrightnessContrastSettings& settings,
                                            bool allow_identity = false);
  [[nodiscard]] Layer build_adjustment_layer(QString label, const AdjustmentSettings& settings);
  void update_adjustment_layer_preview(QString label, const AdjustmentSettings& settings, bool enabled,
                                       std::optional<LayerId>& preview_id,
                                       std::optional<LayerId> restore_active_layer);
  void remove_adjustment_layer_preview(std::optional<LayerId>& preview_id,
                                       std::optional<LayerId> restore_active_layer);
  void create_adjustment_layer(QString label, const AdjustmentSettings& settings);
  void edit_active_adjustment_layer();
  // Runs the settings dialog of `original`'s kind (Levels, Curves, ...). `preview` shows
  // candidate settings live, or nullopt to show the original again. With an adjustment
  // layer id, Curves offers Auto and canvas sampling from the layers below that layer.
  // Shared by adjustment layers and adjustment Smart Filters.
  [[nodiscard]] std::optional<AdjustmentSettings> request_adjustment_settings(
      const AdjustmentSettings& original,
      const std::function<void(const std::optional<AdjustmentSettings>&)>& preview,
      std::optional<LayerId> adjustment_layer_id = std::nullopt);
  // Opens the dialog of an adjustment Smart Filter entry (main_window_smart_filter_adjustments.cpp).
  void edit_adjustment_smart_filter(LayerId layer_id, std::size_t execution_index);
  // A new empty pixel layer above the selection. The settings come from the New Layer
  // dialog (GitHub issue 275); without them the layer gets the next default name. `below`
  // (the footer's Ctrl-click, GitHub issue 467) puts it under the active layer instead, except
  // under a Background.
  void add_layer(const NewLayerSettings* settings = nullptr, bool below = false);
  void add_layer_with_dialog();
  void create_layer_folder();
  void create_layer_folder_from_layers(std::vector<LayerId> ids);
  // Artboards (main_window_artboards.cpp, docs/artboards.md). Every edit is one undo step
  // and grows the canvas until the artboards fit, the view following the artwork.
  void handle_artboard_edit(const ArtboardEditRequest& request);
  // Selecting an artboard with the Move tool (a canvas click or its Layers panel row)
  // names the Artboard tool and its hotkey in the status bar, since the "+" buttons,
  // handles and copies live there (GitHub issue 259). Nothing with any other tool.
  void show_artboard_tool_hint_for_move_tool();
  std::optional<LayerId> create_artboard(QRect rect, std::string name, ArtboardBackground background, RgbColor color,
                                         const QString& undo_label);
  // `field_edit`: a value from an artboard X/Y/W/H field (artboard_field_edit_run_).
  void move_artboard(LayerId id, QPoint delta, bool duplicate, bool nudge, bool field_edit = false);
  void resize_artboard(LayerId id, QRect rect, bool field_edit = false);
  void set_artboard_background(LayerId id, ArtboardBackground background, RgbColor color);
  void add_adjacent_artboard(LayerId id, int side);
  void rename_artboard(LayerId id);
  void new_artboard();
  // The New Artboard dialog: Name, Size preset, Width, Height, Background. `layers_size`
  // (Artboard from Layers, #838) starts Width and Height there with Size on Custom, and the
  // size is not remembered for the next New Artboard. Nullopt on Cancel.
  struct NewArtboardChoice {
    std::string name;
    QSize size;
    ArtboardBackground background{ArtboardBackground::White};
    RgbColor color{255, 255, 255};
  };
  [[nodiscard]] std::optional<NewArtboardChoice> request_new_artboard(const QString& title,
                                                                      std::optional<QSize> layers_size);
  void artboard_from_group();
  void artboard_from_layers();
  void convert_artboard_to_group();
  void fit_canvas_to_artboards_command();
  // Re-renders the filtered Smart Objects in a moved artboard tree; false when one fails.
  bool rerender_moved_artboard_smart_objects(LayerId root_id);
  // After an artboard edit changed the canvas: Canvas Size's selection and channel rules,
  // and a pan by the coordinate shift so the artwork stays put on screen.
  void reset_canvas_after_artboard_canvas_change(std::optional<std::array<std::int32_t, 2>> shift);
  // Duplicate Layer of an artboard: each copy goes beside the rightmost artboard.
  void place_duplicated_artboards(const std::vector<LayerId>& copy_ids_top_to_bottom);
  // Auto-nesting after a Move drag: each moved layer joins the artboard under its center,
  // or the top level off every artboard (tools/artboardAutoNest).
  void refresh_after_artboard_nesting();
  void sync_artboard_controls();
  void apply_artboard_size_option(QSize size, bool field_edit = false);
  void apply_artboard_background_option(const QString& token, bool from_properties);
  void add_artboard_beside();
  void apply_properties_artboard_rect();
  // A scrub of an artboard X/Y/W/H field previews on the canvas (preview_artboard_rect)
  // and commits once at its editingFinished, like an Artboard-tool drag: running the
  // whole resize per pixel made scrubs on large documents slow. false when there is no
  // artboard to preview (the options-bar W/H then only set the new-artboard size).
  bool preview_artboard_field_rect(bool from_properties);
  void commit_artboard_field_preview();
  // `rows_unchanged`: the edit kept every layer and its place (a resize, a plain move, a
  // background), so the Layers panel restamps its thumbnails instead of rebuilding every
  // row widget, whose construction and QSS polish dominated each commit on Windows.
  void finish_artboard_edit(const QString& status, std::optional<LayerId> select, bool rows_unchanged = false);
  void build_properties_artboard_panel(QWidget* parent, QVBoxLayout* layout);
  // One Properties size block: "W: [ ] (link) H: [ ]" over "X: [ ] Y: [ ]", pixel-native
  // fields that follow the ruler unit and take typed units. The shape rows and the layer
  // rows (GitHub issue 693) are both built by build_properties_size_panel, so they look
  // and behave alike; the caller connects the fields. Names and tooltips are QT_TR_NOOP
  // sources of this class.
  struct PropertiesSizePanelSpec {
    const char* panel_name;
    const char* width_name;
    const char* link_name;
    const char* height_name;
    const char* x_name;
    const char* y_name;
    const char* width_tooltip;
    const char* link_tooltip;
    const char* height_tooltip;
    const char* x_tooltip;
    const char* y_tooltip;
  };
  struct PropertiesSizePanel {
    QWidget* panel{nullptr};
    UnitSpinBox* width{nullptr};
    UnitSpinBox* height{nullptr};
    UnitSpinBox* x{nullptr};
    UnitSpinBox* y{nullptr};
    QPushButton* link{nullptr};
  };
  PropertiesSizePanel build_properties_size_panel(QWidget* parent, const PropertiesSizePanelSpec& spec);
  // The layer rows (GitHub issue 693): the frame of the selected pixel, text or smart
  // object layers, folders included (CanvasWidget::layer_frame_state). sync shows it (hidden
  // with nothing to measure, disabled when Free Transform would refuse); an edit is
  // debounced, then applied through CanvasWidget::set_layer_frame as one undo step, and
  // dropped when the selection changed meanwhile.
  void sync_layer_size_fields();
  void handle_layer_size_value_changed(bool width_changed, double value);
  void schedule_layer_size_apply(bool size_edit);
  bool apply_layer_size_fields();
  [[nodiscard]] std::vector<std::int64_t> layer_size_target_key() const;
  [[nodiscard]] bool layer_size_fields_take_edits() const;
  [[nodiscard]] std::pair<ArtboardBackground, RgbColor> current_artboard_background() const;
  [[nodiscard]] QSize current_artboard_size() const;
  void layer_via_copy();
  void layer_via_cut();
  // Who a Layer Mask or Vector Mask command acts on (local-029). The Layer menu, the Layers
  // panel menus and the footer act on every selected layer the command applies to, as one undo
  // step; a row's own link button, a thumbnail's toggle and the Properties panel act on that
  // one layer.
  enum class MaskCommandScope { SelectedLayers, ActiveLayer };
  // The selection, or the active layer alone when the scope asks for it or the selection does
  // not hold it (a thumbnail menu made another row active). Panel order.
  [[nodiscard]] std::vector<LayerId> mask_command_layer_ids(MaskCommandScope scope) const;
  // Of those, the ones `applies` accepts; the active layer first when it qualifies, so a toggle
  // takes its new state from it.
  [[nodiscard]] std::vector<LayerId> mask_command_targets(
      MaskCommandScope scope, const std::function<bool(const Layer&)>& applies) const;
  // The Layer Mask menus' state over the selection: whether any selected layer with unlocked
  // pixels offers Add, a mask (Delete, Link, Disable, Invert) or Apply, and the layer whose
  // mask the checkable entries show (the active one when it qualifies).
  struct LayerMaskCommandState {
    bool any_add{false};
    bool any_mask{false};
    bool any_apply{false};
    const Layer* toggle_layer{nullptr};
  };
  [[nodiscard]] LayerMaskCommandState layer_mask_command_state() const;
  // refresh_layer_list, which keeps only the active row selected, then the same selected rows
  // again, so a mask command over several layers leaves the selection as it was.
  void refresh_layer_list_keeping_selection();
  // The status error of a raster mask command that found no layer to act on.
  void report_no_layer_mask_targets(MaskCommandScope scope);
  // `hide` (the footer button's Alt-click, #400): hide all, or hide the selection. Adds a mask
  // to every selected pixel, adjustment or group layer that can take one.
  void add_layer_mask(bool hide = false);
  // Whether Add Layer Mask would do something right now: a selected eligible
  // (pixel/adjustment/group, pixels unlocked) layer, with no mask yet or a
  // selection to build one from. Drives the Layers panel footer button.
  [[nodiscard]] bool can_add_layer_mask() const;
  void refresh_add_layer_mask_button_state();
  void refresh_mask_properties_action_states();
  // Whether Edit Layer Styles... has a layer to edit: a selected or active
  // layer that is not locked (the filter edit_active_layer_style applies).
  // Drives the Layers panel footer's Layer Styles button (GitHub issue 94).
  [[nodiscard]] bool can_edit_layer_styles() const;
  void refresh_layer_styles_button_state();
  // The active document's Background layer (core background_layer, GitHub issue 274), or null.
  [[nodiscard]] const Layer* document_background_layer() const;
  [[nodiscard]] bool layer_is_document_background(LayerId id) const;
  // True (after a status error) when `after` would move the Background off the bottom.
  [[nodiscard]] bool refuse_background_stack_change(const std::vector<Layer>& after);
  // Photoshop's Layer from Background: clears the Background's position and transparency
  // locks and names it "Layer 0", one undo step; it is an ordinary layer afterwards.
  void layer_from_background();
  void delete_active_layer_mask(MaskCommandScope scope = MaskCommandScope::SelectedLayers);
  void set_active_layer_mask_linked(bool linked, MaskCommandScope scope = MaskCommandScope::SelectedLayers);
  void set_layer_edit_target_ui(LayerEditTarget target, bool announce);
  [[nodiscard]] bool set_smart_filter_mask_edit_target_ui(
      LayerId layer_id, MaskDisplayMode mode, bool announce);
  void set_channel_edit_target(ChannelPanel::RowKind kind, ChannelId id, bool overlay, bool announce = true);
  void set_mask_overlay_shown(bool shown);
  void set_active_layer_mask_disabled(bool disabled, MaskCommandScope scope = MaskCommandScope::SelectedLayers);
  void invert_active_layer_mask(MaskCommandScope scope = MaskCommandScope::SelectedLayers);
  // Invert (Ctrl+I) with a mask or channel as the edit target.
  void invert_edit_target();
  void apply_active_layer_mask(MaskCommandScope scope = MaskCommandScope::SelectedLayers);
  void duplicate_active_layer();
  // Returns the copies' ids top to bottom (empty when nothing was duplicated);
  // the copies are selected with the topmost active.
  std::vector<LayerId> duplicate_layers(std::vector<LayerId> ids);
  // Cross-document layer copy: a Layers-panel drag dropped on another
  // document's canvas or tab, Duplicate Layer to Document, and
  // layer.duplicate(target) all end here.
  struct CrossDocumentLayerPlacement {
    // Canvas drop: center the copied set's movable extent on this document
    // point of the target.
    std::optional<QPoint> drop_document_point;
    // Shift-drop, tab drop, dialog, scripts: keep the source coordinates when
    // the documents share dimensions, else center on the target canvas.
    bool keep_source_position{false};
    // Convert to Layers: translate the copies by exactly this offset (the
    // Smart Object's placement) instead of either rule above.
    std::optional<QPoint> exact_offset;
    // Convert to Layers: every copy keeps its name, colliding or not.
    bool keep_names{false};
  };
  // Mutates target.document only: no undo push, no refresh, no activation.
  // before_mutation runs after validation and before the first target
  // mutation (the UI pushes the target's undo snapshot there; scripts call
  // prepare_mutation). Returns the new root ids top to bottom; empty (with
  // *error set when non-null) on refusal.
  std::vector<LayerId> copy_layers_between_sessions(DocumentSession& source, std::vector<LayerId> ids,
                                                    DocumentSession& target,
                                                    const CrossDocumentLayerPlacement& placement,
                                                    const std::function<bool()>& before_mutation,
                                                    QString* error);
  // The Document-level core of copy_layers_between_sessions, also used by Files
  // as Layers, whose source is a temporary Document decoded from a file rather
  // than a session. Same contract: mutates target only, before_mutation runs
  // after validation, returns the new root ids top to bottom.
  std::vector<LayerId> copy_layers_between_documents(const Document& source, const QString& source_path,
                                                     std::vector<LayerId> ids, Document& target,
                                                     const QString& target_path, const CrossDocumentLayerPlacement& placement,
                                                     const std::function<bool()>& before_mutation, QString* error);
  // Adds each asset's layers to the session with that id as independent copies, above its
  // active layer and selected, one undo step for the whole call. The placement centers them
  // on a canvas drop point or, without one, on the canvas.
  bool place_assets(const QStringList& asset_ids, std::int64_t target_session_id,
                    const CrossDocumentLayerPlacement& placement);
  // The interactive flow around copy_layers_between_sessions: the target's
  // undo snapshot, refresh, activation of the target, and selecting the
  // copies. Sessions are addressed by id: a document may close mid-drag.
  // single_copy_name renames a lone copy inside the same undo step (the
  // dialog's "As:" field).
  bool duplicate_layers_to_session(std::int64_t source_session_id, std::vector<LayerId> ids,
                                   std::int64_t target_session_id, CrossDocumentLayerPlacement placement,
                                   std::optional<std::string> single_copy_name = std::nullopt);
  // Duplicate Layer to Document...: Photoshop's Duplicate Layer dialog with a
  // destination document (another open session, or a new document the
  // source's size).
  void duplicate_layer_to_document();
  // Rename Layer (menu, context menu, F2): edits the active
  // layer's name in place in the Layers panel when its row is visible and it is
  // the only selected layer (Photoshop), else through the rename dialog.
  void rename_active_layer();
  // Shared commit for the dialog and the inline editor: trims, ignores an empty
  // or unchanged name, records one "Rename layer" undo step.
  void apply_layer_rename(LayerId id, const QString& name);
  // Animation Preview's name-token edits: stamps (a value) or strips (nullopt) the
  // trailing frame-time token on the selected (else active) layers' names, or on every
  // top-level layer with all_layers, as one undoable rename batch.
  void set_selected_layers_frame_time(std::optional<std::uint32_t> delay_ms, bool all_layers = false);
  // start_effect opens the dialog on that effect's `start_index` instance, turned on
  // (the footer menu) unless `enable_start_effect` is false (the panel's effect rows).
  // start_page StylePresets opens it on the saved and imported styles (GitHub issue 756).
  void edit_active_layer_style(std::optional<LayerStyleEffect> start_effect = std::nullopt,
                               std::size_t start_index = 0, bool enable_start_effect = true,
                               LayerStyleStartPage start_page = LayerStyleStartPage::Default);
  // The Layers panel's effect rows (GitHub issue 256): the master "effects visible"
  // switch, one effect's visibility, and the Layer Style dialog opened on one effect.
  // Each change is one undo step; a locked layer refuses.
  void set_layer_effects_visible(LayerId layer_id, bool visible);
  void set_layer_effect_enabled(LayerId layer_id, LayerStyleEffect effect, std::size_t index, bool enabled);
  // One effect of a press-drag along the effect eyes (LayerListWidget's effect sweep):
  // every change that carries the same nonzero `gesture` lands in one undo step, named
  // after the effect while it is the only one and "Hide Effects" or "Show Effects" after.
  void sweep_layer_effect_enabled(LayerId layer_id, LayerStyleEffect effect, std::size_t index, bool enabled,
                                  std::uint64_t gesture);
  void edit_layer_effect(LayerId layer_id, LayerStyleEffect effect, std::size_t index);
  // Removes that effect instance (one undo step; the saved PSD drops it).
  void delete_layer_effect(LayerId layer_id, LayerStyleEffect effect, std::size_t index);
  // The effect row's own right-click menu: Edit, Hide/Show, Delete.
  void show_layer_effect_context_menu(LayerId layer_id, LayerStyleEffect effect, std::size_t index,
                                      QPoint global_position);
  // The effect rows' disclosure state: closed by default; opening a layer's list, and
  // `reveal_layer_effects` (an effect added this session) marks it open. Saved with the file
  // (PSD flags bit 5, issue 361); a toggle is not an edit.
  void toggle_layer_effects_expanded(LayerId layer_id);
  void reveal_layer_effects(LayerId layer_id);
  // The Smart Filter rows' disclosure state (issue 361): open by default; adding a filter opens it.
  void toggle_layer_smart_filters_expanded(LayerId layer_id);
  // A nonzero `edit_run_token` folds the edit into the undo step that token opened; the
  // step is then renamed `run_undo_text`. `Visibility` is an edit that only shows or hides
  // effects: the layer's cached effect masks stay in use (image_document_io.hpp,
  // carry_style_masks_across_effect_visibility_edit), so the next frame recomputes none.
  enum class LayerEffectRowEdit { Structure, Visibility };
  bool apply_layer_effect_row_edit(LayerId layer_id, const QString& undo_text, const QString& status_text,
                                   const std::function<bool(LayerStyle&)>& edit,
                                   LayerEffectRowEdit kind = LayerEffectRowEdit::Structure,
                                   std::uint64_t edit_run_token = 0, const QString& run_undo_text = QString());
  void copy_active_layer_style();
  void paste_layer_style_to_selected_layers();
  void delete_selected_layer_styles();
  void refresh_layer_style_action_states();
  // Layer > Hide & Lock and Layer > Layer Style (GitHub issue 627): the lock checks, the
  // style page entries' and style clipboard's enabled states, and the effects switch.
  void refresh_layer_menu_lock_and_style_states();
  // Layer > Fill and Adjustment Layer > Fill Layer Settings... (GitHub issue 627): the fill
  // dialog for selected fill layers, as the layer context menu's Edit Fill Settings....
  void edit_active_fill_layer_settings();
  // Layer color labels (GitHub issue 244): one undo step that labels every
  // selected (else the active) layer, groups included.
  void set_selected_layers_color(LayerColorLabel label);
  // Fills `menu` with the shared None..Gray actions, creating them on first use.
  void populate_layer_color_actions(QMenu* menu);
  // Checks the action matching the selection's common label (none when mixed).
  void refresh_layer_color_action_states();
  // Layer linking (GitHub issue 656; docs/layer-panel.md, "Linked layers"): Link Layers gives
  // the selected layers one link group, Unlink Layers clears theirs, each one undo step; Select
  // Linked Layers selects every layer linked to a selected one.
  void link_selected_layers();
  void unlink_selected_layers();
  void select_linked_layers();
  // Layer > Arrange's Link/Unlink entry and the footer's link button: unlinks a selection that
  // is already one link group, else links.
  void toggle_selected_layers_link();
  // Enabled states of the actions and the footer button and the toggle's text, from the selection.
  void refresh_layer_link_action_states();
  [[nodiscard]] bool can_link_selected_layers() const;
  [[nodiscard]] bool selected_layers_have_links() const;
  // Every selected layer shares one link group (a single linked layer counts).
  [[nodiscard]] bool selected_layers_are_one_link_group() const;
  // The Rasterize submenu's rows, shared by Layer > Rasterize and the Layers panel context menu
  // (GitHub issue 627): the rasterize actions, Trace Image to Shapes, and on a text layer the
  // Type menu's Convert to Shape and Create Work Path. Rebuilt when the menu opens.
  void populate_layer_rasterize_menu(QMenu* menu);
  void rasterize_active_layers();
  void rasterize_layer_ids(const std::vector<LayerId>& ids);
  void rasterize_active_layer_styles();
  // Vector shape tools (main_window_vector.cpp): a released Shape/Path-mode
  // drag arrives here with edge-coordinate bounds (Line passes its endpoints).
  void handle_vector_shape_drawn(patchy::LiveShapeKind kind, QRectF bounds, QPointF line_start,
                                 QPointF line_end);
  // Shared tail of a live-shape commit (drag or Create dialog): box corners,
  // the line hull, then the vector-mask / Path / Shape routing.
  void commit_live_shape(patchy::LiveShapeParams params);
  // A tapped Rectangle/Ellipse/Polygon/Custom Shape tool asks for dimensions
  // (shape_create_dialog.hpp); the accepted shape commits like a drag.
  void handle_shape_create_requested(CanvasTool tool, QPointF document_point);
  void create_shape_layer_from_drag(const patchy::LiveShapeParams& params);
  void add_drag_to_work_path(const patchy::LiveShapeParams& params);
  // A live Polygon/Star (GitHub #521) inscribed in `box` with the bar's Sides and Star inset.
  [[nodiscard]] patchy::LiveShapeParams polygon_live_shape_params(QRectF box, double angle_radians) const;
  // The combine index a shape commit uses: the options-bar setting, or Add for a
  // shape drag pressed with Shift (GitHub issue 313; the setting itself is untouched).
  [[nodiscard]] int effective_vector_combine_index() const;
  // `library_shape_id`: the Custom Shape library entry a new layer was stamped from
  // (VectorShapeContent::library_shape_id); extending a layer clears its id.
  void create_or_extend_shape_layer(std::vector<patchy::PathSubpath> subpaths,
                                    std::optional<patchy::LiveShapeParams> origination,
                                    const QString& name_pattern, std::string library_shape_id = {},
                                    patchy::LiveShapeKind drawn_kind = patchy::LiveShapeKind::None);
  void handle_vector_path_committed(patchy::VectorPath path, bool closed, VectorPathSource source);
  // `live` (GitHub #521) keeps a Rectangle, Ellipse or Polygon component's parameters on the
  // path, so the Properties panel can still change them afterwards.
  void add_subpaths_to_work_path(std::vector<patchy::PathSubpath> subpaths,
                                 std::optional<patchy::LiveShapeParams> live = std::nullopt);
  // The fill and stroke a new shape gets from the options bar. `line`: for a line, whose
  // stroke is centered unless a saved stroke preset chose its alignment.
  [[nodiscard]] patchy::VectorShapeContent current_shape_appearance_content(bool line = false) const;
  void refresh_vector_tool_options_visibility();
  void refresh_path_point_count_chip();
  // Layer > Shape commands (docs/vector-commands-shapes.md).
  void simplify_target_path();
  void combine_selected_shape_layers(patchy::PathCombineOp op);
  void refresh_combine_shapes_action_states();
  // Copy / Paste Shape Attributes (#839): the active shape's fill and stroke, pasted onto every
  // selected editable shape with a path in one undo step; the geometry stays.
  void copy_shape_attributes();
  void paste_shape_attributes();
  // The shape Copy Shape Attributes reads: the active layer when it is a shape with a path.
  [[nodiscard]] const Layer* shape_attributes_source() const;
  // Point, segment and component commands (GitHub #555, main_window_path_components.cpp;
  // docs/vector-path-edits.md "Point and segment commands", "Component commands").
  void create_path_component_actions(QMenu* layer_shape_menu);
  void refresh_path_edit_action_states();
  void run_path_point_command(int command);  // a CanvasWidget::PathPointCommand value
  // Edit > Cut/Copy act on the selected components while Path or Direct Select has some.
  [[nodiscard]] bool path_component_clipboard_active() const;
  void copy_path_components(bool cutting);
  // Pastes copied components into the target path, or as a new shape layer; false when the
  // clipboard holds none.
  bool paste_path_components();
  void color_selected_path_components();
  // Merge Shapes (GitHub #555): the selected components (all of the target path's when none are
  // selected; two or more selected shape layers combine first) become one outline.
  void merge_selected_path_components();
  // Split Shapes (#587): each selected component (every one of the target path's when none are
  // selected) becomes one component per outer outline, its holes with it.
  void split_selected_path_components();
  // Layer > Arrange > Align on two or more shapes picked with Path Select or Direct Select: they
  // align inside their layer or path, to their joint bounds (or the canvas with Align to Canvas).
  // False when there are not two such shapes (the layer alignment runs instead).
  bool align_selected_path_components(AlignEdge edge);
  // Why Merge Shapes cannot run now (empty: it can; "-": no document or canvas).
  [[nodiscard]] QString merge_shapes_refusal() const;
  // Why Split Shapes cannot run now (empty: it can; "-": no document or canvas).
  [[nodiscard]] QString split_shapes_refusal() const;
  bool set_selected_path_components_color(QColor color);
  void selected_path_components_to_new_layer(bool keep_originals);
  // Removes `groups` from the target path inside an open undo step; a shape layer left empty goes.
  void remove_path_components_in_open_undo_step(const std::vector<int>& groups);
  // A new shape layer (not inserted) with the options-bar appearance, named "Shape N".
  [[nodiscard]] Layer shape_layer_from_subpaths(std::vector<patchy::PathSubpath> subpaths);
  [[nodiscard]] std::string unused_duplicate_layer_name(const std::string& source_name);
  // Replaces a shape layer's content and re-rasterizes it (no undo step); paint parts drop
  // groups the path no longer has.
  void write_shape_layer_content(Layer& layer, patchy::VectorShapeContent content);
  void update_vector_swatch_icons();
  // The shape tools' draw options that Shape and Pixels modes share (GitHub issue 716): the
  // style a canvas paints pixel shapes with, built from the fill and stroke mirrors; and the
  // pass that puts the draw-mode buttons and the alignment list on those mirrors, greys the
  // group that is not drawn and hands the style to the active canvas.
  [[nodiscard]] ShapePixelStyle shape_pixel_style_for_canvas();
  void refresh_shape_draw_controls();
  // Updates what the shape bar shows (ShapePixelOptions::shown_fill, shown_stroke, size_live)
  // and the size pair's values; true when a widget's visibility has to change.
  bool sync_shape_bar_state();
  void queue_shape_bar_refresh();
  bool refreshing_shape_bar_{false};
  bool shape_bar_refresh_queued_{false};
  // The options bar's paint chip (the shape Fill/Stroke swatches and the Text color
  // button), drawn at the button's icon size with the theme's swatch outline.
  [[nodiscard]] QIcon options_bar_swatch_icon(const patchy::VectorFill& paint, const QToolButton& button);
  // Options-bar paint pickers (main_window_vector.cpp): the swatch buttons pop
  // a None/Solid/Gradient/Pattern menu editing the mirrors above; with an
  // editable shape layer active the edit ALSO applies to that layer
  // (Photoshop's live options-bar editing).
  void show_vector_paint_menu(bool for_stroke);
  void pick_vector_solid_color(bool for_stroke);
  // A Palette swatch click: recolors the options-bar solid Fill (or, with No Fill, an
  // enabled solid Stroke) and the selected shape layers. Gradient/pattern paint is left alone.
  void apply_swatch_color_to_shape_paint(QColor color);
  // An eyedropper pick recolors the selected shape layers like a swatch click
  // (GitHub issue 67): with the Eyedropper tool, or an Alt-pick while the shape
  // appearance controls are live. Alt-picks from painting tools only set the
  // foreground.
  void apply_picked_color_to_selected_shapes(QColor color);
  // What a pick read (GitHub issue 891): the status bar message, and with Pick Opacity on the
  // painting tools' Opacity (docs/pick-tool.md, "Alpha and Pick Opacity").
  void take_picked_sample(const PickedSample& sample);
  void take_picked_opacity(const PickedSample& sample);
  // Names the key the active shortcut set gives the painting tools' pick.
  void refresh_pick_opacity_tooltip();
  // The Foreground color panel while the shape controls are live: the swatch
  // rule, one undo step a drag through queue_shape_appearance_edit (GitHub issue 67).
  void apply_foreground_color_to_shape_paint(QColor color);
  // Shared body: writes `color` into the options-bar solid Fill (or an enabled
  // solid Stroke when the fill is No Fill) and applies that field to the
  // selected shape layers, as one undo step now or debounced. Callers gate it.
  void apply_solid_color_to_shape_paint(QColor color, bool debounce, bool fill_layers_too = false);
  // The options-bar appearance as ShapeAppearanceSettings with `fields` (or
  // the kind/stroke basics when empty) captured as its edits.
  [[nodiscard]] ShapeAppearanceSettings options_bar_appearance_settings(const std::vector<std::string>& fields) const;
  // apply_options_bar_appearance_to_active_shape without its live-controls
  // gate: builds the settings from the options bar and commits `fields`.
  bool commit_options_bar_appearance_fields(const std::vector<std::string>& fields, bool fill_layers_too = false);
  void pick_vector_gradient(bool for_stroke);
  void pick_vector_pattern(bool for_stroke);
  [[nodiscard]] patchy::Layer* editable_active_vector_shape_layer();
  [[nodiscard]] std::vector<patchy::LayerId> editable_selected_shape_layer_ids() const;
  // The editable selected shape layers that have a path: a Color, Gradient or Pattern fill
  // layer is left out. What Paste Shape Attributes writes to, with any tool.
  [[nodiscard]] std::vector<patchy::LayerId> selected_path_shape_layer_ids() const;
  // Of those, the ones the active tool's options bar shows and edits: the shapes the tool
  // draws (options_bar_edits_shape). With only a fill layer (GitHub #583, #754) or a shape
  // of another kind (#858) selected there are none, and the bar keeps the next shape's
  // values. Every edit made in the bar goes through this list.
  [[nodiscard]] std::vector<patchy::LayerId> options_bar_shape_layer_ids() const;
  // Rectangle, Ellipse, Polygon, Line and Custom Shape edit a layer that holds a shape of
  // their kind (shape_component_kinds), the Pen one that holds a plain path or several
  // kinds. Path Select and Direct Select, whose bar is the selected shape's, edit every one.
  [[nodiscard]] bool options_bar_edits_shape(const patchy::VectorShapeContent& content) const;
  [[nodiscard]] bool vector_appearance_controls_live() const;
  // Resolves a pattern id to renderable tiles: document store first, then the
  // library, then the bundled presets (the rasterizer's own fallback order).
  [[nodiscard]] std::optional<patchy::PatternResource> resolve_vector_pattern_resource(
      const std::string& pattern_id);
  void sync_shape_appearance_options_from_active_layer();
  void refresh_vector_stroke_controls();
  // The options bar's stroke width doubles as the stroke switch (GitHub issue 311): it shows
  // 0 while the stroke is off, and a 0 entry turns it off while keeping the last real width.
  double vector_stroke_field_value() const;
  void set_vector_stroke_width_from_field(double value);
  // The options bar's dash combo (GitHub #556 and #557 follow-up), one stroke list: the
  // built-in dash presets, the saved stroke presets (item data kSavedStrokePresetRow + index),
  // Custom (kStrokeComboCustomRow; shown only for a selected pattern nothing matches, not
  // pickable), then Manage Presets... (kStrokeComboManageRow, opens the Stroke Presets
  // manager). A built-in applies with its caps and corners (apply_stroke_dash_preset); a saved
  // preset sets Align, Caps, Corners, the dashes and the offset. Both reach new shapes and the
  // selected shape layers. rebuild_ refills the items after the saved list changes; refresh_
  // selects the entry `shown` matches (a saved preset before a built-in), or the one for the
  // selection or new shapes.
  void set_vector_stroke_dash_preset_from_combo(patchy::StrokeDashPreset preset);
  void apply_vector_stroke_style_preset(const StrokeStylePreset& preset);
  void rebuild_vector_stroke_dash_combo();
  void refresh_vector_stroke_dash_combo(const patchy::VectorStroke& shown);
  void refresh_vector_stroke_dash_combo();
  static constexpr int kStrokeComboCustomRow = -1;
  static constexpr int kStrokeComboManageRow = -2;
  // A dash preset picked or synced from a layer also updates the saved-preset line settings.
  void set_new_shape_stroke_dash_preset(patchy::StrokeDashPreset preset);
  bool apply_options_bar_appearance_to_active_shape(const std::vector<std::string>& fields = {});
  void schedule_vector_appearance_apply();
  void finish_pending_shape_appearance_edit();
  void apply_selected_shape_corner_radius(double radius);
  // The Line bar's Weight and arrowhead toggles on the selected line layers (GitHub #622).
  void apply_selected_line_weight(double weight);
  void apply_selected_line_arrowhead(bool at_end, bool on);
  void sync_line_options_from_selection(const std::vector<LayerId>& ids);
  // One value of an options-bar field for the selected shapes (the Stroke width, Rectangle
  // Radius, Line Weight, a Color panel drag). It shows on the shapes at once and belongs to
  // a gesture, one undo step: the first value that changes a layer records the step
  // (commit_shape_appearance_edit), later values of the same field rewrite the same layers
  // from the gesture's copies, as the Shape Appearance window's run does (GitHub #822; until
  // then the value waited for a quarter second without another one, so a scrubbed shape
  // stood still until the drag paused). Only the newest value of an event-loop pass is
  // applied. The gesture ends a quarter second after its last value (not while a scrub is
  // still held), on another field, and in finish_pending_shape_appearance_edit.
  // `after_commit` runs after each value that is applied.
  void queue_shape_appearance_edit(const ShapeAppearanceSettings& settings, std::function<void()> after_commit = {});
  struct OptionsBarShapeEdit;
  void open_options_bar_shape_edit_pass(const std::shared_ptr<OptionsBarShapeEdit>& edit);
  void apply_options_bar_shape_edit_value(const std::shared_ptr<OptionsBarShapeEdit>& edit,
                                          const ShapeAppearanceSettings& settings);
  void end_options_bar_shape_edit();
  // A gesture on shapes too large to bake between two pointer moves bakes on a worker, one
  // render at a time, and a finished render lands on the layers while the newest value
  // waits (the modal dialog's preview rule). False when `settings` changes no layer.
  bool start_options_bar_shape_render(const std::shared_ptr<OptionsBarShapeEdit>& edit,
                                      const ShapeAppearanceSettings& settings, std::uint64_t value);
  void land_options_bar_shape_render(const std::shared_ptr<OptionsBarShapeEdit>& edit, std::uint64_t generation,
                                     std::uint64_t value, bool rendered,
                                     const std::shared_ptr<std::vector<Layer>>& layers);
  // Says in the status bar why a stroke width does not thicken a selected line whose stroke
  // is aligned Inside.
  void note_inside_stroke_on_selected_lines();
  bool commit_shape_appearance_edit(const std::vector<LayerId>& ids,
                                    const ShapeAppearanceSettings& settings);
  // Options-bar W / H of the active shape layer (Photoshop's readouts): the
  // spins mirror its path bounds and a debounced edit scales the shape about
  // its top-left corner (live shapes stay live under an axis-aligned scale).
  void sync_vector_shape_size_spins();
  void handle_vector_shape_size_value_changed(bool width_changed, double value);
  // The size the fields hold: the bar's, or the Properties panel's while the bar's are off.
  [[nodiscard]] QSizeF shape_size_field_values() const;
  // True when the options bar's size fields act on the selected shape or path: not on a
  // shape layer another tool draws (the Properties panel's fields do).
  [[nodiscard]] bool options_bar_size_controls_live();
  // Applies the fields' size now, as a finished gesture of its own.
  bool apply_options_bar_size_to_active_shape();
  // What the size fields and the Properties panel's live-shape rows act on (GitHub #521): the
  // active shape layer (whole, or the components Path/Direct Select selected), or the selected
  // components of the targeted work path, saved path or vector mask.
  struct PathComponentTarget {
    std::optional<LayerId> shape_layer;
    std::optional<LayerId> mask_layer;
    std::optional<patchy::DocumentPathId> document_path;
    std::vector<int> groups;  // the selected components; empty = the whole path
  };
  [[nodiscard]] std::optional<PathComponentTarget> path_component_target();
  [[nodiscard]] const patchy::VectorPath* path_component_target_path(const PathComponentTarget& target);
  [[nodiscard]] std::optional<patchy::VectorPathBounds> path_component_target_bounds(const PathComponentTarget& target);
  // The live Rectangle / Ellipse / Polygon parameters of the target's one component.
  [[nodiscard]] std::optional<patchy::LiveShapeParams> path_component_live_shape(const PathComponentTarget& target);
  // Scales (about the origin, then translates) the target's components; one undo step.
  bool apply_path_component_geometry(const PathComponentTarget& target, double scale_x, double scale_y,
                                     double translate_x, double translate_y);
  // The same scale without history or panel refreshes (a live preview); `also_changed` joins
  // a shape layer's repaint (what an earlier preview covered).
  bool transform_path_component_target(const PathComponentTarget& target, double scale_x, double scale_y,
                                       double translate_x, double translate_y, QRect also_changed = {});
  // Turns the target's components by `degrees` (clockwise) about the pivot; one "Rotate"
  // undo step. A component whose live parameters can say the turn stays live
  // (rotate_live_shape_params); any other becomes a plain path.
  bool apply_path_component_rotation(const PathComponentTarget& target, double pivot_x, double pivot_y,
                                     double degrees);
  // The same turn without history or panel refreshes (a live preview).
  bool rotate_path_component_target(const PathComponentTarget& target, double pivot_x, double pivot_y,
                                    double degrees, QRect also_changed = {});
  // A shape tool's box drag (GitHub issues 690 and 716): the box of the active shape layer,
  // or in Path mode of the picked components of a work or saved path, went from `from` to
  // `to`, or was turned about its center. Preview changes the shape without history, Commit
  // lands it as one "Shape size" or "Rotate" step, Cancel restores it.
  void handle_shape_box_edit(const ShapeBoxEdit& edit, ShapeResizePhase phase, std::uint64_t serial);
  // A drag of one of a live Polygon's or Line's two points (GitHub issue 690 follow-up):
  // `to` holds the component's parameters now. Preview regenerates the component from them
  // without history, Commit lands it as one "Edit shape" step, Cancel restores the layer.
  void handle_shape_point_edit(LayerId layer_id, const patchy::LiveShapeParams& to, ShapeResizePhase phase,
                               std::uint64_t serial);
  // The bookkeeping both share: every preview starts from the layer as it was at the press
  // (`preview` gets what the last preview covered, for its repaint), Commit restores that
  // layer and runs `commit`, which pushes its own undo step; Cancel, or an edit that is not
  // `editable`, only restores.
  void run_shape_handle_edit(LayerId layer_id, ShapeResizePhase phase, std::uint64_t serial, bool editable,
                             const std::function<void(QRect covered)>& preview,
                             const std::function<void()>& commit);
  // The same bookkeeping for a work or saved path (Path mode): the path as it was at the press.
  void run_path_handle_edit(DocumentPathId path_id, ShapeResizePhase phase, std::uint64_t serial, bool editable,
                            const std::function<void()>& preview, const std::function<void()>& commit);
  // Regenerates one live component of a shape layer from `params` (no history, no panel
  // refresh). False when the layer has no live component of that kind and index.
  bool replace_shape_layer_live_component(LayerId layer_id, const patchy::LiveShapeParams& params,
                                          QRect also_changed = {});
  // Rewrites the target's live parameters and regenerates its component; one undo step.
  // With `field` (the spin box the value came from) the values of one scrub, or values less
  // than a quarter second apart, share one step (GitHub #822): each shows at once and
  // folds into the step the first one recorded (push_undo_snapshot's edit-run token).
  bool apply_live_shape_component_edit(const std::function<void(patchy::LiveShapeParams&)>& edit,
                                       const QObject* field = nullptr);
  [[nodiscard]] std::uint64_t live_shape_field_run_token(const QObject* field);
  void refresh_properties_live_shape_panel();
  // The Polygon bar's Sides, Star inset and Radius show the selected live polygon's values
  // (the component a bar edit changes), or the tool's own settings when none is selected
  // (GitHub #810). Showing them edits nothing and leaves the tool's settings alone.
  void sync_polygon_options_from_selection();
  void show_polygon_options(const std::optional<patchy::LiveShapeParams>& selected);
  // Path selection changes: the size fields and live rows follow the selected components.
  void refresh_path_component_controls();
  // One value of a size field (the bar's W / H, the Style row's pair behind them, the
  // Properties panel's X / Y / W / H) for the shape being worked on: it shows at once, scaled
  // from the shape as the gesture found it, and the gesture (a scrub, a held arrow, typed
  // digits) is one "Shape size" undo step (GitHub #822 follow-up; it used to wait a quarter
  // second without another value). The rules are the appearance fields' gesture's
  // (queue_shape_appearance_edit): the newest value of an event-loop pass, a large shape on
  // a worker, the end a quarter second after the last value (not while a scrub is held or a
  // bake runs) and in finish_pending_shape_appearance_edit.
  void schedule_vector_shape_size_apply();
  struct ShapeSizeEdit;
  // The box a size value asks for, in document pixels.
  struct ShapeSizeBox {
    double left{0.0};
    double top{0.0};
    double width{0.0};
    double height{0.0};
  };
  void apply_shape_size_edit_value(const std::shared_ptr<ShapeSizeEdit>& edit, const ShapeSizeBox& box);
  // Puts the gesture's copy back and scales it to `box`, on this thread.
  void write_shape_size_edit_step(ShapeSizeEdit& edit, const ShapeSizeBox& box);
  void start_shape_size_render(const std::shared_ptr<ShapeSizeEdit>& edit, const ShapeSizeBox& box,
                               std::uint64_t value);
  void land_shape_size_render(const std::shared_ptr<ShapeSizeEdit>& edit, std::uint64_t generation,
                              std::uint64_t value, bool rendered, const std::shared_ptr<Layer>& layer);
  void end_shape_size_edit();
  // Per-mode visibility of the shape tools' options widgets, evaluated once
  // per refresh so refresh_options_bar sets each widget's FINAL state in a
  // single setVisible (a show-then-hide pass wrapped the bar for one frame).
  struct VectorOptionModeRules {
    bool refine{false};       // a shape or path-select tool is active
    bool select_tool{false};  // Path Select / Direct Select
    bool live_shape{false};   // an editable shape layer is active
    bool vector_mode{false};
    bool shape_mode{false};
    // Pixels mode on a tool that paints pixels with the bar's fill and stroke (GitHub issue
    // 716): the draw-mode buttons and the Fill and Stroke groups show there too.
    bool pixel_style{false};
  };
  [[nodiscard]] VectorOptionModeRules vector_option_mode_rules();
  // The rules for `tool` as if it were active (the Options bar measures every
  // tool's row to keep one height across tool switches, GitHub issue 91).
  [[nodiscard]] VectorOptionModeRules vector_option_mode_rules(CanvasTool tool, bool live_shape) const;
  [[nodiscard]] bool vector_option_widget_visible(const VectorOptionModeRules& rules,
                                                  QWidget* widget) const;
  [[nodiscard]] QBrush vector_fill_preview_brush(const patchy::VectorFill& fill) const;
  // Fill/stroke editing (main_window_vector.cpp): the live-preview appearance
  // dialog for the active shape layer, and Layer > New Fill Layer creation
  // (a shape layer with an empty path = the whole canvas).
  // Every UI entry point (menus, badge, options bar, Properties, double-clicks) opens the
  // stay-open Shape Appearance window (ShapeAppearancePanel, docs/vector-tools-appearance-window.md).
  bool edit_active_shape_appearance();
  // The modal dialog under the preview-dialog edit lock: New Fill Layer's settings
  // (record_undo false), the options bar's color and pattern pickers (`editor`), and the
  // dialogs the stay-open window opens from its rows.
  // options_bar_edit: the editor is one of the options bar's paint pickers, which leave the
  // fill layers in the selection alone (options_bar_shape_layer_ids).
  bool edit_active_shape_appearance_modal(bool record_undo = true,
      std::function<std::optional<ShapeAppearanceSettings>(const ShapeAppearanceSettings&,
          std::function<void(const ShapeAppearanceSettings&)>)> editor = {}, bool options_bar_edit = false);
  // The stay-open window's host side. A target is a session id and layer ids, resolved
  // again on every use; nothing here keeps a layer or document pointer between events.
  [[nodiscard]] QString shape_appearance_panel_unavailable_reason() const;
  [[nodiscard]] std::optional<ShapeAppearanceTarget> shape_appearance_panel_target();
  // One change from the window: the first of a gesture records the undo step
  // (commit_shape_appearance_edit), later ones rewrite the same layers in place.
  void apply_live_shape_appearance_edit(const ShapeAppearanceSettings& settings);
  void write_live_shape_appearance_step(ShapeAppearanceLiveRun& run, const ShapeAppearanceSettings& settings,
                                        bool draft);
  // A run is over (the window's or an options-bar gesture's): a draft bake is made exact and
  // the canvas and panels take the layers as they are now.
  void finish_live_shape_appearance_run(ShapeAppearanceLiveRun& finished);
  // The controls that show a shape's values (options bar, Properties, the Layers panel's
  // Opacity, the Shape Appearance window) follow once the caller that ended a run is done.
  void queue_shape_appearance_controls_refresh();
  // Ends the window's open gesture. finish_pending_shape_appearance_edit calls it, so every
  // history, selection, document and tab transition ends the gesture first.
  void end_live_shape_appearance_run();
  void run_shape_appearance_panel_child_dialog(const std::function<bool()>& body);
  // Called from the refresh hubs (refresh_layer_controls, refresh_options_bar) and when
  // the edit lock is taken; a no-op until the window has been opened once.
  void sync_shape_appearance_panel();
  // Every canvas shows the gradient handles under any tool while the window is open with
  // its Show gradient handles box ticked (GitHub issue 694).
  void sync_shape_appearance_gradient_handles();
  void hide_shape_appearance_panel_for_shutdown();
  // The layers `settings` changes, built from `originals` (null, locked and non-shape
  // entries are skipped; `keep_unchanged` returns the others as they are). The document's
  // pattern store must be the one `originals` use and is left holding what the result needs.
  // `drafted`, when given, allows the draft bake for a large full-canvas gradient fill and
  // reports whether any layer took it (the caller owes an exact bake).
  // With `unbaked` the changed layers get their new shape but keep their old pixels, and
  // their places in the result are listed there: the caller bakes them
  // (update_vector_shape_raster), on a worker when they are large.
  [[nodiscard]] std::vector<Layer> shape_appearance_edit_layers(const std::vector<const Layer*>& originals,
                                                               const ShapeAppearanceSettings& settings,
                                                               bool keep_unchanged, bool* drafted = nullptr,
                                                               std::vector<std::size_t>* unbaked = nullptr);
  void create_fill_layer_with_appearance(const VectorFill& fill, const QString& name);
  // `bake` off leaves the raster for the caller (a background bake).
  [[nodiscard]] Layer build_fill_layer(const patchy::VectorFill& fill, const QString& name, bool bake = true);
  [[nodiscard]] QString unique_fill_layer_name(const QString& base);
  // `bake_in_background` lets a large fill's raster be made off the GUI thread (the
  // Gradient tool's release, below); the layer then joins the document when it is ready.
  void create_fill_layer(const patchy::VectorFill& fill, const QString& name, QString label,
                         float opacity = 1.0F, bool bake_in_background = false);
  // A Gradient Fill commit whose exact raster is baked in the background (GitHub #714
  // follow-up, docs/gradients-fill-handles.md "Release without a pause"): the release of a
  // handle drag or of a Fill Layer mode drag returns at once, the canvas keeps the
  // committed picture and handles up, and the document takes the layer, as one undo step,
  // when the bake is done. Until then the document is exactly as it was before the release.
  // A commit made on the same fill while one is pending queues behind it (its bake starts
  // at once, from the pending shape), so a second quick drag does not wait either; they
  // land in order, one undo step each.
  // finish_pending_gradient_fill_bake() waits for every bake and lands them now; everything
  // that reads or changes the document as a whole calls it first
  // (finish_pending_shape_appearance_edit does).
  struct PendingGradientFillBake;
  // The oldest pending commit; later ones hang off it in order.
  std::shared_ptr<PendingGradientFillBake> pending_gradient_fill_bake_;
  std::uint64_t gradient_fill_bake_token_{0};
  [[nodiscard]] bool gradient_fill_bake_runs_in_background(const Layer& fill);
  void start_gradient_fill_bake(std::shared_ptr<PendingGradientFillBake> pending);
  void finish_pending_gradient_fill_bake();
  // Lands the pending commits in order: all of them, waiting for their bakes (`wait`), or
  // only those whose bake is done.
  void land_gradient_fill_bakes(bool wait);
  void land_gradient_fill_bake(const PendingGradientFillBake& pending, PendingGradientFillBake* next);
  // The last pending commit when every pending one edits `layer_id` and the layer is still
  // as the first found it, so one more can queue behind them; null otherwise.
  [[nodiscard]] std::shared_ptr<PendingGradientFillBake> gradient_fill_bake_queue_tail(LayerId layer_id);
  // finish_pending_shape_appearance_edit without landing a gradient bake: for the handle
  // drag that starts on top of one.
  void finish_pending_shape_appearance_edit_alone();
  // The Gradient tool's Fill Layer mode (GitHub issue 580): a released drag rewrites the
  // active Gradient Fill layer's gradient, or adds a new Gradient Fill layer above.
  void handle_gradient_fill_drawn(QPoint from, QPoint to);
  // The Gradient tool's handles on the active Gradient Fill (GitHub issue 663): Preview
  // renders the edited gradient without history, Commit lands it as one undo step named
  // `undo_label`, Cancel restores the layer as it was before the drag. `target` is the
  // gradient edited: the fill's, or the stroke's (the Shape Appearance window's handles,
  // GitHub issue 694).
  void handle_gradient_fill_handle_edit(LayerId layer_id, const LayerStyleGradient& gradient,
                                        GradientFillEditPhase phase, std::uint64_t serial, const QString& undo_label,
                                        GradientHandleTarget target = GradientHandleTarget::Fill);
  // A double-click on a color stop handle: the color picker, previewing live.
  void handle_gradient_fill_stop_color_requested(LayerId layer_id, int stop_index,
                                                 GradientHandleTarget target = GradientHandleTarget::Fill);
  // Stores `gradient` on the layer and bakes it: exactly, or as the fast draft
  // (update_gradient_fill_draft_raster) for a live preview of a fill over `draft_bounds`.
  void apply_gradient_fill_handle_gradient(LayerId layer_id, const LayerStyleGradient& gradient,
                                           std::optional<Rect> draft_bounds = std::nullopt,
                                           GradientHandleTarget target = GradientHandleTarget::Fill);
  void new_solid_color_fill_layer();
  void new_gradient_fill_layer();
  void new_pattern_fill_layer();
  void populate_new_fill_layer_menu(QMenu* menu, const QString& object_name_prefix = {});
  // Vector masks (main_window_vector.cpp).
  [[nodiscard]] patchy::Layer* vector_mask_command_layer(bool require_mask);
  // Every layer in the scope a vector mask command applies to (local-029), the active one first
  // when it qualifies; empty after the active layer's status error when none does.
  [[nodiscard]] std::vector<LayerId> vector_mask_command_ids(bool require_mask, MaskCommandScope scope);
  void add_vector_mask(bool hide_all, bool from_work_path);
  void delete_active_vector_mask(MaskCommandScope scope = MaskCommandScope::SelectedLayers);
  void set_active_layer_vector_mask_disabled(bool disabled,
                                             MaskCommandScope scope = MaskCommandScope::SelectedLayers);
  void set_active_layer_vector_mask_linked(bool linked, MaskCommandScope scope = MaskCommandScope::SelectedLayers);
  // Density and Feather of a layer's raster or vector mask (mask_properties_dialog.hpp).
  void edit_layer_mask_properties(patchy::LayerId id, bool vector_mask);
  void rasterize_active_vector_mask(MaskCommandScope scope = MaskCommandScope::SelectedLayers);
  void populate_vector_mask_menu(QMenu* menu, const QString& object_name_prefix = {});
  // Paths panel (main_window_paths.cpp).
  [[nodiscard]] const patchy::VectorPath* resolved_panel_path(QString* name = nullptr) const;
  [[nodiscard]] const patchy::VectorPath* resolved_row_path(int kind, patchy::DocumentPathId id,
                                                            QString* name = nullptr) const;
  void refresh_paths_panel();
  // What the panel's row for the active layer stands for. refresh_paths_panel names the row
  // by it and Delete Path deletes by it, so the two cannot disagree.
  enum class LayerPathRowKind { None, TextBoundary, ShapePath, VectorMask };
  [[nodiscard]] LayerPathRowKind active_layer_path_row_kind() const;
  void handle_paths_panel_target(int kind, patchy::DocumentPathId id);
  void handle_paths_panel_deselect();
  void load_path_as_selection(int kind, patchy::DocumentPathId id);
  void reorder_paths_from_panel(std::vector<patchy::DocumentPathId> order);
  // The one targeting sink: records the id, clears any dismissed-row state,
  // syncs the canvas, and refreshes the panel (row highlight + overlay).
  void target_document_path_row(patchy::DocumentPathId id);
  // Before the canvas path menu opens: with no Paths panel row targeted, targets
  // the row of the path the path tools edit, so the menu's path commands
  // (which act on the panel's row) apply to the path under the pointer.
  void target_canvas_path_in_paths_panel();
  // Why each Paths panel row command would refuse now, in the commands' own
  // status wording.
  [[nodiscard]] PathCommandRefusals paths_panel_command_refusals() const;
  // Why Fill Path and Stroke Path cannot paint into the active layer, or empty.
  [[nodiscard]] QString path_paint_target_refusal() const;
  void rename_document_path(patchy::DocumentPathId id, const QString& name);
  [[nodiscard]] QString unique_saved_path_name();
  void save_work_path_as_named();
  void new_saved_path();
  void duplicate_selected_path();
  void toggle_selected_path_clipping();
  void delete_selected_path();
  // Delete Path on the active layer's own row: a text boundary or a shape path is the layer's
  // content, so the layer goes; a vector mask row deletes the mask.
  void delete_active_layer_path_row();
  void fill_active_path();
  void stroke_active_path();
  void make_selection_from_path();
  void make_work_path_from_selection();
  // Type > Convert to Shape: every selected text layer becomes a shape layer made from its
  // glyph outlines, in place (one undo step); Type > Create Work Path: the same outlines as the
  // work path, the text kept (GitHub issue 598; main_window_text_outlines.cpp).
  void convert_text_layers_to_shapes();
  void create_work_path_from_text();
  // Type Mask commit (GitHub issue 670; docs/type-mask.md): the letters of `text_layer` (never
  // added to the document) as a selection, combined by `operation` (0 replace, 1 add,
  // 2 subtract, 3 intersect) in one history step. False, with the status message, when the
  // text has no outlines.
  bool apply_type_mask_selection(const Layer& text_layer, int operation);
  // Type > Rasterize Type Layer (GitHub issue 650): Layer > Rasterize for the selected text
  // layers only.
  void rasterize_text_layers();
  // Checks the Type menu's Alignment, Direction, Orientation, Anti-Alias and OpenType entries
  // from the live session or the selected text layer, and turns off a submenu with nothing to
  // act on (GitHub issue 650).
  void refresh_type_menu_states();
  // Type > Flip Text on Path: every selected path-text layer's contour reversed and the text
  // drawn again, so it runs back along the same stretch on the other side of the line. One undo
  // step; the same operation as the session's middle mark and layer.flipTextPath().
  void flip_text_on_path();
  void refresh_flip_text_on_path_action_state();
  // Trace Image to Shapes: the active pixel layer through the image-trace
  // dialog into a group of shape layers above it (the source is hidden).
  void trace_image_to_shapes();
  // Builds the group of shape layers for an already computed trace of
  // `source_id` (one undo entry); returns the group id or nullopt when the
  // result is empty or the source vanished. Shared by the menu command and
  // the scripting API.
  std::optional<LayerId> insert_image_trace_layers(LayerId source_id, const patchy::ImageTraceResult& result);
  // Custom shapes (main_window_vector.cpp).
  [[nodiscard]] CustomShapeLibrary& custom_shape_library();
  // The library with the bundled game-icons pack loaded (GitHub #521): the picker, the Shapes
  // Manager and scripts. The first load also closes the pack's folders in the picker once.
  CustomShapeLibrary& custom_shape_library_with_bundled();
  void refresh_custom_shape_combo();
  void apply_custom_shape_selection();
  void define_custom_shape_from_path();
  // The Photoshop Shapes-panel SVG import: one stampable custom shape per
  // file (paint ignored, geometry merged and unit-normalized). The _with_path
  // form is the dialogless core so tests can drive it.
  void define_custom_shape_from_svg_file();
  bool define_custom_shape_from_svg_path(const QString& path);
  // Edit > Paste of system-clipboard SVG (image/svg+xml data or <svg> text)
  // as editable shape layers; false = not SVG content, use the normal paste.
  bool paste_svg_from_clipboard();
  void export_smart_object_contents();
  void open_smart_object_contents();
  // A paint tool pressed on smart-object pixels (CanvasWidget's paint-prompt
  // callback): offer Edit Contents / Rasterize / Cancel. The press itself was
  // consumed by the canvas, so Rasterize leaves the user to stroke again.
  void prompt_paint_on_smart_object(CanvasWidget* canvas, LayerId layer_id);
  bool commit_smart_object_child_session(DocumentSession& child_session);
  // Edit in Default App (GitHub issue 620; docs/smart-object-editing.md): embedded contents
  // Patchy can't re-encode (SVG and the like) open as a temp copy in the system's app for
  // that file type, and every save there re-embeds the bytes as one undo step.
  // Edit Contents' question box for such contents: Edit in Default App, Export, or Cancel.
  void offer_external_smart_object_edit(const std::string& source_uuid);
  // Writes the current bytes of `source_uuid` (an embedded element of `target`) to
  // the document's patchy-so-edit-* temp folder under the element's file name and
  // watches that file; `launch` opens it with QDesktopServices. The file path, or
  // nullopt with a status error.
  std::optional<QString> start_external_smart_object_edit(DocumentSession& target, const std::string& source_uuid,
                                                          bool launch);
  // Re-embeds the watched file at `path` into its document: a fresh element uuid,
  // every layer sharing it re-rendered, one "Edit Smart Object Contents" undo step.
  // False when nothing changed (same bytes) or the update failed (status error).
  bool apply_external_smart_object_edit(const QString& path);
  void external_smart_object_edit_file_changed(const QString& path);
  void apply_pending_external_smart_object_edits();
  // Stops watching the session's edits and deletes their temp files (document close).
  void stop_external_smart_object_edits_for_session(std::int64_t session_id);
  void refresh_external_smart_object_after_save(DocumentSession& child_session);
  void update_smart_object_content();
  // The Update Smart Object Content core, shared with layer.updateSmartObject():
  // re-reads the linked file behind `layer_id`, stamps the link, and re-renders
  // every layer sharing that source in `target`. before_mutation runs once, right
  // before the document changes (the caller's undo snapshot); returning false
  // abandons the update. Returns how many layers were re-rendered, or 0 with
  // *error set. No refresh or status message: callers own those.
  int update_linked_smart_object(DocumentSession& target, LayerId layer_id,
                                 const std::function<bool()>& before_mutation, QString* error);
  // layer.rerenderSmartObject(): renders the embedded smart object behind `layer_id`
  // again from the file bytes it stores, for every layer sharing that source (a PSD
  // also carries pixels for the layer, which are what is shown until then). Same
  // contract as update_linked_smart_object.
  int rerender_embedded_smart_object(DocumentSession& target, LayerId layer_id,
                                     const std::function<bool()>& before_mutation, QString* error);
  void relink_smart_object_contents();
  void relink_smart_object_contents_with_path(const QString& path);
  // Where the relink file dialog opens: the last relinked file's folder this session, else the
  // usual start folder.
  [[nodiscard]] QString relink_dialog_initial_path() const;
  // The Missing Linked Files dialog (GitHub issue 257): after an interactive open when
  // imports/showMissingLinksDialog allows (`on_open`), one row per linked smart object file the
  // document cannot find, each with Relink... (the Relink to File flow for a layer placed from
  // it) and a Continue button that keeps the stored previews.
  void show_missing_linked_files_dialog(bool on_open);
  // Relinks every layer placed from the missing link element `source_uuid` to `path` through
  // relink_smart_object_contents_with_path; the new file name on success.
  std::optional<QString> relink_missing_smart_object_source(const std::string& source_uuid, const QString& path);
  void embed_linked_smart_object();
  // `vector_contents` (a source carrying the file bytes) lets each layer rasterize
  // vector artwork at its own placement scale instead of resampling `rendered_image`.
  bool refresh_smart_object_layers_for_source(Document& target_document,
                                              const std::string& source_uuid,
                                              const QImage& rendered_image,
                                              double content_dpi,
                                              bool include_external_locked,
                                              bool rekey_placed_instances = false,
                                              std::string_view replacement_source_uuid = {},
                                              const SmartObjectSource* vector_contents = nullptr);
  void replace_smart_object_contents();
  void replace_smart_object_contents_with_path(const QString& path);
  void convert_to_smart_object();
  // The conversion core: wraps exactly these layers (a root-dropped selection)
  // into one embedded smart object. Returns false when refused or the child
  // write fails; every failure path reports its own error.
  bool convert_layers_to_smart_object(const std::vector<LayerId>& selected_ids);
  void new_smart_object_via_copy();
  // Layer > Smart Objects > Convert to Layers: replaces the active embedded Smart
  // Object with a folder holding its contents' layers, mapped through the
  // placement (docs/smart-object-editing.md).
  void convert_smart_object_to_layers();
  // File > Place Embedded and Place Linked pick one file or several (GitHub issue 796);
  // each file becomes its own smart object layer, in the order picked, as one undo step.
  void place_embedded_file();
  void place_embedded_file_with_path(const QString& path);
  // File > Place Linked: the smart object references the file on disk instead of
  // holding a copy (docs/smart-object-editing.md, "Place Linked").
  void place_linked_file();
  void place_linked_file_with_path(const QString& path);
  // The two commands' shared core after the pick: places `paths` into the active
  // document, reports the count on the status bar and every failure in one box.
  void place_picked_files_as_smart_objects(const QStringList& paths, bool linked);
  // Where and how large a placed file lands. With nothing set the file lands at its
  // physical size, centered, scaled down to fit a smaller canvas (Photoshop's rule).
  struct SmartObjectPlaceOptions {
    bool linked{false};
    // Top-left corner of the placed rectangle in document pixels; an unset axis centers.
    std::optional<double> x;
    std::optional<double> y;
    // Where the placed rectangle's center lands when an axis has no x or y, in document
    // pixels; unset is the canvas center. The Place commands and the canvas drop pass the
    // selection's center here (selection_place_center, GitHub issue 814); scripts never do.
    std::optional<QPointF> center;
    // Placed size in document pixels; one of them alone keeps the aspect ratio.
    std::optional<double> width;
    std::optional<double> height;
    // Uniform scale of the physical size (1 = 100%); ignored when a size is given.
    std::optional<double> scale;
    // Layer name; the file's base name when empty.
    QString name;
  };
  // The center of the bounding rectangle of `target`'s selection, in document pixels, or
  // nullopt with no selection: where File > Place Embedded, Place Linked and a canvas drop
  // center what they place (GitHub issue 814). The rectangle is Edit > Paste's
  // (CanvasWidget::selected_document_rect), so an irregular selection uses its bounds.
  [[nodiscard]] std::optional<QPointF> selection_place_center(const DocumentSession& target) const;
  // The Place Embedded / Place Linked core, shared with doc.addSmartObject: adds
  // `path` to `target` as a smart-object layer on top and makes it active. A linked
  // placement of a file the document already links shares that element. before_mutation
  // runs once, right before the document changes (the caller's undo snapshot);
  // returning false abandons the placement. Returns the new layer's id, or nullopt
  // with *error set. No refresh or status message: callers own those. A caller that
  // already read the file (load_smart_object_file_probe) passes it as loaded_contents.
  std::optional<LayerId> place_file_as_smart_object(DocumentSession& target, const QString& path,
                                                    const SmartObjectPlaceOptions& options,
                                                    const std::function<bool()>& before_mutation, QString* error,
                                                    const SmartObjectSource* loaded_contents = nullptr);
  // Places each file in order into the session with that id under one undo step named
  // `undo_label` (the snapshot before the first file that places), skipping files that
  // fail. A file with a non-null source is placed from it instead of read again. Refreshes
  // the panels when anything placed; status and failure messages are the caller's.
  struct SmartObjectBatchPlacement {
    QStringList placed_names;
    QStringList failures;
  };
  SmartObjectBatchPlacement place_files_as_smart_objects(
      std::int64_t target_session_id, const std::vector<std::pair<QString, const SmartObjectSource*>>& files,
      const SmartObjectPlaceOptions& options, const QString& undo_label);
  // A canvas drop under Preferences > Application "Files dropped on a canvas: Place as
  // Smart Object" (GitHub issue 749; docs/smart-object-editing.md, "Canvas drops"):
  // embeds every file Place Embedded takes into the session with that id, one undo step
  // for the whole drop, and returns the paths that still open as tabs.
  QStringList place_dropped_files_as_smart_objects(std::int64_t target_session_id, const QStringList& paths);
  void delete_active_layer();
  void delete_layers(std::vector<LayerId> ids);
  // delete_layers without its own undo entry: the caller already opened one
  // (a path Delete that emptied shape layers, GitHub issue 315).
  void remove_layers_in_open_undo_step(std::vector<LayerId> ids);
  void move_active_layer(int direction);
  // Layer > Arrange > Bring to Front / Send to Back (GitHub issue 468): the selected layers to
  // the top or bottom of their own folder, above a Background; one undo step.
  void arrange_selected_layers_to_end(bool front);
  // Layer > Arrange > Reverse (core reverse_layers), also the animation preview's button.
  void reverse_selected_layers();
  // The footer's Alt-click Move Up / Move Down (GitHub issue 470): the selected layers leave
  // their folder, just above or below it; one undo step.
  void move_selected_layers_out_of_folder(bool above);
  void handle_layer_drop();
  // The Alt-drop branch of handle_layer_drop: clones the dragged roots and
  // moves the clones to the drop position, leaving the originals in place.
  void duplicate_layers_for_drop(const LayerDropRequest& request);
  void reorder_layers_from_list();
  void toggle_layer_folder_expanded(LayerId id, bool include_nested = false);
  void toggle_all_layer_folders_expanded(LayerId reference_id);
  // Selects the layer's row, rebuilding the rows only when a collapsed ancestor or the
  // name filter hides it. The list scrolls only when the row is off screen; `clicked_in_panel`
  // (the row's own badge buttons) also keeps a partly visible row where the pointer found it
  // (GitHub issue 266).
  void reveal_layer_in_layer_list(LayerId id, bool clicked_in_panel = false);
  void select_layers_in_layer_list(const std::vector<LayerId>& ids, LayerId active_id,
                                   bool clicked_in_panel = false);
  // The Layers panel filter menu (GitHub issue 671): the criteria live in the session
  // (DocumentSession::layer_filter); the name text in layerNameFilterEdit.
  [[nodiscard]] bool layer_list_filter_active() const;
  void set_layer_list_filter_bit(int group, std::uint32_t bit, bool on);
  void set_layer_list_filter_selected_only(bool on);
  // Clears the criteria and the name text, then rebuilds the rows.
  void clear_layer_list_filter();
  // Clears both without a rebuild (the caller rebuilds).
  void clear_layer_list_filter_silently();
  void refresh_layer_filter_controls();
  void show_layer_filter_menu();
  void build_layer_filter_menu();
  // Rebuilds the rows for a filter change, keeping the selected rows that remain listed.
  void refresh_layer_list_for_filter();
  // Select > Deselect Layers: no selected rows and no active layer.
  void deselect_all_layers();
  // Select > All Layers (GitHub issue 479): every row of the Layers panel but the Background.
  void select_all_layers();
  // Select > Layer Below / Layer Above (#541): direction -1 steps down the panel's rows, +1 up;
  // extend adds the next row past the selection's edge.
  void step_layer_selection(int direction, bool extend);
  // For a command that needs a layer: with no active layer, a one-layer
  // document's only layer becomes the selection instead of the command
  // refusing. Call it right before the command reads its target. See
  // docs/layer-panel-selection.md, "Deselected state".
  void select_only_layer_if_none_active();
  // For a command that needs a target layer: select_only_layer_if_none_active, then, when
  // still no layer is selected, show_select_layer_first(command) and return false. Use it in
  // place of a silent return so a hotkey never fires and does nothing.
  [[nodiscard]] bool require_target_layer(const QString& command);
  // The one refusal for a command that needs a layer and has none: "<command>: select a layer
  // first" in the red status bar (select_layer_first_message).
  void show_select_layer_first(const QString& command);
  void zoom_canvas_to_layer_content(LayerId id);
  void set_layer_visibility_from_item(QListWidgetItem* item);
  // `gesture` is the eye press-drag the change belongs to (LayerListWidget's visibility sweep),
  // 0 outside one. Showing a layer inside a hidden folder says so in the status bar, naming
  // the folder, and the rest of that gesture leaves the message up (local-085).
  void set_layer_visibility(LayerId id, bool visible, std::uint64_t gesture = 0);
  // The innermost hidden folder (or artboard) that holds the layer, or null when every one of
  // its folders shows.
  [[nodiscard]] const Layer* nearest_hidden_ancestor_folder(LayerId id) const;
  void isolate_layer_visibility(LayerId id);
  // Show All Layers / Hide All Layers from the eye menu (#407): every layer at every depth,
  // outside history like an eye click.
  void set_all_layers_visible(bool visible);
  // Layer > Hide Layers / Show Layers (#546) and the text that follows the selection.
  void toggle_selected_layers_visibility();
  void refresh_layer_visibility_action_text();
  void sync_layer_row_visibility_indicators();
  void show_layer_context_menu(QPoint position);
  // Layers panel thumbnail gestures (main_window_layer_thumbnails.cpp): a thumbnail part loaded as
  // a selection (operation 0 replace, 1 add, 2 subtract, 3 intersect; #433), the short menus on a
  // layer or mask thumbnail (false when the point is on neither; #431, #432), and the footer
  // Delete button, which removes a targeted mask instead of the layer (#441). The fx and smart
  // object badges' short menus (false when the point is on neither; #473, #474).
  void load_layer_part_selection(LayerId id, LayerCtrlClickTarget target, int operation);
  bool show_layer_thumbnail_context_menu(QListWidgetItem* item, QPoint viewport_position);
  bool show_layer_badge_context_menu(QListWidgetItem* item, QPoint viewport_position);
  void delete_from_layers_panel();
  // The Background's shorter row menu (GitHub issue 274) and the eye column's menu: visibility
  // entries for `id` (#407), then the color labels (issue 276).
  void show_background_context_menu(QPoint global_position);
  void show_layer_eye_color_menu(LayerId id, QPoint global_position);
  // Layers panel thumbnail size (GitHub issue 386): the Thumbnail Size submenu on the pixel
  // thumbnail menu (and the row menus only while the size is None, #481), its radio actions, and
  // the setter that saves and rebuilds the rows.
  void add_layer_thumbnail_size_menu(QMenu* menu);
  void set_layer_thumbnail_size(LayerThumbnailSize size);
  // The Thumbnail Display submenu (#481): Preferences' "Zoom layer thumbnails to the layer
  // content" as two radio actions. The setter saves, syncs both and rebuilds the rows.
  void add_layer_thumbnail_bounds_actions(QMenu* menu);
  void set_zoom_layer_thumbnails_to_content(bool zoom);
  // Customize Layers Panel's row options (GitHub issue 680; layer_row_options.hpp): stores them
  // and rebuilds the rows when they changed.
  void apply_layer_row_options(const LayerRowOptions& options);
  // Shows or hides the Layers panel's Fill field for layer_row_options_.show_fill (issue 680
  // follow-up). Display only: no layer's fill opacity changes.
  void apply_layer_fill_field_visibility();
  // Ends a thumbnail's own right-click menu (pixel, layer mask and vector mask thumbnails) with the
  // Thumbnail Size and Thumbnail Display submenus, after a separator (#481).
  void add_layer_thumbnail_view_menus(QMenu* menu);
  // Layer export (#462, main_window_files.cpp; docs/layer-drag-duplicate.md): Quick Export as
  // PNG (choose_format false) and Export As... for the selected layers, each its own file named
  // after the layer (a group as its composite; a mask source writes each selected layer's mask
  // of that kind instead).
  // add_layer_export_actions adds both shared actions to a context menu.
  void add_layer_export_actions(QMenu* menu);
  // Adds a separator and the row menus' Export submenu (layerContextExportMenu): the export
  // actions, a separator, then Duplicate Layer (or Group) to Document..., which it returns
  // (main_window_layer_ops.cpp; the row menu and the Background's menu, #657).
  QAction* add_layer_context_export_menu(QMenu* menu, bool group_target);
  void export_selected_layers(bool choose_format, LayerExportSource source = LayerExportSource::Layer);
  bool handle_layer_action_button_drag_event(QObject* watched, QEvent* event);
  // The hint naming a Layers footer button's drop action while a layer drag is over it
  // (local-033): drawn inside the window, above the button, and transparent to input.
  void show_layer_drop_hint(QWidget* button);
  void hide_layer_drop_hint();
  // A Layers-panel drag over another document (a session canvas, tabbed or
  // floated, or a document tab): accepts it as a copy and defers the copy.
  bool handle_cross_document_layer_drag_event(QObject* watched, QEvent* event);
  void merge_visible_to_new_layer();
  // Merge Selected to New Layer (Copy) (GitHub issue 475, docs/layer-merging.md): what the
  // selected layers draw, as one new pixel layer above the topmost selected one; the
  // originals stay. One undo step.
  void merge_selected_to_new_layer();
  // Merge Visible in place (GitHub issue 294, docs/layer-merging.md): one undo step,
  // hidden layers stay; off while fewer than two visible layers draw.
  void merge_visible_layers();
  void refresh_merge_visible_action_state();
  // Enabled state of the shared Smart Objects actions (Layer menu and layer context menu).
  void refresh_smart_object_action_states();
  // Edit > Transform > Reset Rotation and Skew (docs/free-transform-reset.md): takes the turn and
  // the slant out of the selected text layers and Smart Objects, one undo step for all of them.
  void reset_layer_rotation_and_skew();
  // The same command in an open Free Transform: the box stands upright, the session stays open.
  void reset_transform_session_rotation_and_skew();
  // On while a selected layer, or the open Free Transform's box, has something to reset; off
  // during Warp and a path transform.
  void refresh_reset_rotation_skew_action_state();
  void flatten_image();
  void merge_down();
  // Merge Down's refusal to put pixels on an adjustment layer Patchy only keeps.
  void report_merge_onto_adjustment_placeholder();
  void fill_active_layer();
  // Edit > Fill...'s blending (GitHub issue 530). Set, it replaces the Fill tool's Opacity and
  // Soft for a pixel layer fill; mask, channel and Quick Mask fills ignore it like Opacity.
  // `pattern_tile` (GitHub issue 743), when not empty, fills a pixel layer with that tile
  // repeated from the document origin instead of the color.
  struct FillCommandBlend {
    int opacity{100};
    patchy::PaintMode mode{};
    bool preserve_transparency{false};
    patchy::PixelBuffer pattern_tile{};
  };
  // `intensity_stops` scales the color in linear light on 32-bit layers (the foreground's or
  // background's Intensity; core/hdr_color.hpp).
  void fill_active_layer_with_color(QColor color, QString label,
                                    std::optional<FillCommandBlend> blend = std::nullopt,
                                    double intensity_stops = 0.0);
  // Edit > Fill... (GitHub issue 530): the Fill dialog, then one Fill history step.
  void edit_fill_dialog();
  void clear_active_layer();
  void stroke_selection();
  // Edit > Remove Object: the dialog (Reroll, Tone match, Edge feather,
  // Duplicate to New Layer) that fills on a worker thread, previews into the
  // active layer, and pushes one history entry on OK.
  void remove_object_dialog();
  // Edit > Fill's Content-Aware (GitHub issue 575): Remove Object's default fill of the
  // selection with no dialog, one history entry; `to_new_layer` puts the filled selection
  // on a new layer above the active one, with `blend` (Normal where the document's depth
  // lacks it) and `opacity_percent` (1..100), and leaves the layer as it was.
  void content_aware_fill_selection(bool to_new_layer, BlendMode blend = BlendMode::Normal,
                                    int opacity_percent = 100);
  // Select Subject, Select Background and Remove Background (main_window_ai_selection.cpp,
  // docs/ai-selection.md): one BiRefNet pass over the merged document under a cancellable
  // progress dialog (compute_subject_matte, which names `command` in its errors), then the
  // matte combines with the selection by `mode`, inverted for the background, or becomes the
  // active layer's mask (one undo step). The run_ forms report failures through `error`
  // instead of the status bar; all return false on failure or cancel.
  void select_subject(SelectionMode mode);
  bool run_select_subject(SelectionMode mode, QString* error);
  void select_background(SelectionMode mode);
  bool run_select_background(SelectionMode mode, QString* error);
  void remove_background();
  bool run_remove_background(QString* error);
  std::optional<patchy::ai::AiMask> compute_subject_matte(const QString& command, QString* error);
  // The one-time High Quality offer, from the tool's first activation or the first
  // right-click Select Object; never offscreen (unless a test opts in) or unattended.
  void maybe_offer_high_quality_object_selection_model();
  bool offer_high_quality_object_selection_model();
  void refresh_object_select_model_combo();
  bool high_quality_offer_in_offscreen_tests_{false};  // MainWindowTestAccess opts in
  // Variation continuity: a dialog opened again on the same selection (a
  // hash of the selection region) continues after the last variation it
  // showed instead of repeating variation 1; another selection starts fresh.
  std::uint64_t remove_object_last_selection_hash_{0};
  int remove_object_last_attempt_{-1};
  void apply_brush_tip_to_canvas(CanvasWidget* canvas);
  // Turns the active tip's static angle by this many degrees (negative: counterclockwise on
  // screen), wrapped into (-180, 180]: the canvas Left/Right keys and the Rotate Brush
  // commands (GitHub issue 708). False when the active tool's strokes take no tip angle
  // (tool_stroke_uses_tip_shape) or a stroke is live. No undo step; a sampled tip's angle is saved to the tip library once the
  // keys rest (flush_pending_brush_rotation), Round and Square keep theirs for the session.
  bool rotate_brush_tip(int degrees);
  void flush_pending_brush_rotation();
  // Sets the active tip's static angle and roundness as the Brush Dynamics popup's Tip Shape
  // fields do (the canvas menu's rows, GitHub issue 734): the canvas and its cursor at once,
  // the popup's model, and for a library tip the sidecar once the edits rest.
  void set_brush_tip_base_shape(double angle_degrees, int roundness);
  // The canvas menu's brush settings rows for a footprint tool (GitHub issue 734): Size and
  // Soft, Roundness and Angle where its strokes take the tip shape, Smooth where it smooths.
  void add_brush_context_rows(CanvasBrushPanel& panel, CanvasTool tool);
  void import_brush_tips_from_abr();
  void open_brush_tip_manager(QWidget* parent = nullptr);
  // Edit > Presets and the Preferences Presets page (GitHub issue 485): the
  // preset managers. Use applies the choice to the tool it belongs to (Gradient
  // tool, Pattern Stamp, Custom Shape); the Styles manager only manages.
  // `parent` owns the dialog (Preferences passes itself so the manager opens
  // over it); null means the main window.
  void open_style_manager(QWidget* parent = nullptr);
  void open_contour_manager(QWidget* parent = nullptr);
  void open_gradient_manager(QWidget* parent = nullptr);
  void open_pattern_manager(QWidget* parent = nullptr);
  void open_custom_shape_manager(QWidget* parent = nullptr);
  void open_stroke_preset_manager(QWidget* parent = nullptr);
  void expand_selection_dialog();
  void contract_selection_dialog();
  void border_selection_dialog();
  void smooth_selection_dialog();
  void feather_selection_dialog();
  // Select > Color Range... (GitHub issue 709; main_window_color_range.cpp, docs/color-range.md).
  void color_range_dialog();
  void toggle_quick_mask_mode();
  // Quick Mask Options (docs/selection-tools.md, "Quick Mask"): the dialog previews on every
  // canvas and saves on OK. `parent` is Preferences when its button opens it.
  void quick_mask_options_dialog(QWidget* parent = nullptr);
  void apply_quick_mask_options(const QuickMaskOptions& options);
  QuickMaskOptions quick_mask_options_;
  void refresh_quick_mask_ui();
  void flip_active_layer_horizontal();
  void flip_active_layer_vertical();
  // Layer > Arrange > Rotate (GitHub issue 139): quarter and half turns of the
  // selected pixel layers about their own centers.
  void rotate_active_layers_clockwise();
  void rotate_active_layers_counterclockwise();
  void rotate_active_layers_180();
  // Layer > Arrange > Align / Distribute on the selected layers (a selected
  // folder moves as one unit); also the Move tool's options-bar buttons.
  // docs/alignment.md owns the Align To rule and the refusal set.
  void align_selected_layers(AlignEdge edge);
  void distribute_selected_layers(DistributeMode mode);
  void set_align_to_canvas(bool align_to_canvas);
  [[nodiscard]] bool align_to_canvas() const noexcept { return align_to_canvas_; }
  // Enables Align with at least one alignable unit and Distribute with three,
  // per selection change (the refresh_combine_shapes_action_states sibling).
  void refresh_layer_alignment_action_states();
  [[nodiscard]] bool refuse_layer_alignment_command();
  void crop_to_selection();
  // Commit of the Crop tool's pending rect; may expand the canvas, and a
  // nonzero box angle straightens the rotated box.
  void commit_crop_rect(QRect rect, double angle_degrees);
  // Perspective Crop commit (GitHub issue 328): rectifies the quad (document space, TL,
  // TR, BR, BL) onto the options bar's W x H (blank: the quad's own edge lengths) and sets
  // its Resolution when one is given. One undo step.
  void commit_perspective_crop_quad(const std::array<QPointF, 4>& quad);
  // Ruler (GitHub issue 331, docs/pick-tool.md): Straighten Layer turns the active layer
  // so the line lies on the nearest axis (one undo step); Straighten Image turns the whole
  // document and crops it to the largest rectangle of its own shape. Both clear the line.
  void straighten_with_ruler(bool whole_image);
  // The Ruler bar's values and button states from the active canvas's line.
  void refresh_ruler_readout();
  void rotate_canvas_clockwise();
  void rotate_canvas_counterclockwise();
  // Image > Rotate 180 / Flip Horizontal / Flip Vertical (GitHub issue 139).
  void rotate_canvas_180();
  void flip_canvas_horizontal();
  void flip_canvas_vertical();
  // `recenter` for the quarter turns: swapped dimensions make the old pan stale.
  void transform_whole_canvas(const char* undo_name, const QString& status, void (*apply)(Document&),
                              bool recenter = false);
  // Runs `change` on a private copy of the active document on a worker while the canvas
  // shows its delayed Processing overlay (the resize_document_image pattern: the displayed
  // document stays whole during the wait), and returns the copy, or nullopt when `change`
  // refused. The caller takes the undo snapshot and assigns the result.
  [[nodiscard]] std::optional<Document> changed_document_with_processing(
      const std::function<bool(Document&)>& change);
  void rotate_active_layers(const char* undo_name, const QString& status, Rect (*turn)(Document&, LayerId));
  // Image > Rotate Arbitrary...: asks for an angle and direction, rotates the whole
  // canvas about its center, and enlarges it to fit (main_window_document_dialogs.cpp).
  void rotate_canvas_arbitrary();
  void toggle_tile_seam_offset();
  [[nodiscard]] std::vector<LayerId> selected_layer_ids() const;
  void report_layer_selection_count(const std::vector<LayerId>& selected_ids);
  [[nodiscard]] std::vector<LayerId> selected_or_active_layer_ids() const;
  [[nodiscard]] std::vector<LayerId> rasterize_target_layer_ids(std::vector<LayerId> selected_ids) const;
  void set_active_layer_from_selection();
  void set_active_layer_opacity(OpacityValue value);
  void apply_pending_layer_opacity();
  void finish_pending_layer_opacity_edit();
  void reset_pending_layer_opacity_edit();
  // Digit keys with a tool that has no opacity of its own (GitHub issue 527): the selected
  // layers' opacity through the Layers panel's field. A run of digits (a two-digit entry
  // included) is one undo entry; it ends a second after the last digit.
  void set_layer_opacity_from_digit_keys(int percent);
  // A bare digit set the Brush's Flow because Airbrush is on: a short fading accent outline
  // on the options bar's Flow field and Airbrush box (local-035). Never takes focus.
  void show_airbrush_flow_digit_cue();
  void set_active_layer_fill_opacity(int value);
  void apply_pending_layer_fill_opacity();
  void finish_pending_layer_fill_opacity_edit();
  void reset_pending_layer_fill_opacity_edit();
  void set_active_layer_blend(int index);
  // Next (+1) or previous (-1) blend mode of the selected layers (GitHub issue 476): one step
  // of the Layers panel's mode list, through set_active_layer_blend.
  void step_layer_blend_mode(int direction);
  // Shift+Alt+letter (GitHub issue 531): sets `mode` on the selected layers, or on the active
  // tool's Mode list as step_layer_blend_mode decides. A mode the list lacks is ignored.
  void set_blend_mode_from_shortcut(BlendMode mode);
  // The options-bar Mode list Next / Previous Blend Mode and the Shift+Alt+letter keys act on
  // instead of the layer's (Brush, Healing Brush), or nullptr.
  [[nodiscard]] QComboBox* blend_mode_shortcut_tool_combo() const;
  void finish_pending_layer_blend_edit();
  // Live blend preview while the panel's blend list is open (GitHub issue 367).
  void begin_layer_blend_preview();
  void preview_layer_blend(int index);
  void apply_pending_layer_blend_preview();
  void end_layer_blend_preview();
  void cancel_layer_blend_preview();
  [[nodiscard]] bool layer_blend_preview_matches_active() const;
  void set_layer_lock_flag_state(LayerId id, LayerLockFlags flag, bool locked);
  void set_active_layer_lock_flag(LayerLockFlags flag, bool locked);
  void set_active_layer_lock_all(bool locked);
  void show_layer_locks_dialog();  // Layer > Lock Layers... (#544)
  void toggle_active_layer_clipping();
  void refresh_layer_clipping_action_state();
  void set_layer_mask_view_shown(bool shown);
  [[nodiscard]] LayerLockFlags layer_id_effective_lock_flags(LayerId id) const;
  [[nodiscard]] LayerLockFlags layer_id_ancestor_lock_flags(LayerId id) const;
  [[nodiscard]] bool layer_id_locks_image_pixels(LayerId id) const;
  [[nodiscard]] bool layer_id_locks_position(LayerId id) const;
  [[nodiscard]] bool layer_id_locks_transparent_pixels(LayerId id) const;
  [[nodiscard]] std::vector<LayerId> layer_ids_without_image_pixel_lock(std::vector<LayerId> ids) const;
  bool show_pixel_lock_message_if_all_locked(const std::vector<LayerId>& requested_ids,
                                             const std::vector<LayerId>& editable_ids);
  void undo();
  void redo();
  // A script's app.discardChanges() (docs/scripting-engine.md): steps the ACTIVE session's
  // history back to the state with `state_id` as one restore and drops the redo states that
  // leaves, so the History panel, revision and modified mark are as they were at that state.
  // False when the state is gone (evicted), the session is not the active one, or a drag,
  // transform or text edit holds the canvas.
  bool discard_history_to_state(DocumentSession& target_session, std::int64_t state_id);
  void push_undo_snapshot(QString label);
  // Session-targeted overload: canvas edit callbacks resolve their OWNING session at
  // fire time, so an edit on a non-active canvas (or an async completion landing after
  // the active document changed) never snapshots the wrong document. The no-session
  // signature above means "the active session". A nonzero `edit_run_token` folds the
  // edit into the top entry when that entry was pushed with the same token and nothing
  // has been recorded, undone or redone since (a held arrow-key nudge, GitHub #659).
  void push_undo_snapshot(DocumentSession& target_session, QString label, std::uint64_t edit_run_token = 0);
  // Push an undo entry for a selection-only edit, holding the pre-edit selection
  // `before` against the current (unchanged) document. When `coalesce` is true
  // and the previous entry was also a coalescing move, the new state merges into
  // it (a run of moves/nudges is a single undo step). Session-targeted only: the
  // one caller is the canvas selection-history callback, which must never default
  // to the active session.
  void push_selection_history(DocumentSession& target_session, QString label,
                              SelectionSnapshot before, bool coalesce = false);
  // Mirror the given effective combine mode onto the Options-bar mode buttons
  // (used for both committed modes and the live Shift/Alt override).
  void update_selection_mode_buttons(SelectionMode mode);
  // Apply the stored per-tool combine modes to a (new) canvas.
  void apply_selection_modes_to_canvas(CanvasWidget* canvas);
  // Make the given selection tool's stored Feather and Anti-alias the current ones: canvas
  // and options-bar controls. Does nothing for a tool without those options.
  void apply_selection_edge_settings_for_tool(CanvasTool tool);
  void refresh_layer_list(bool retire_automation_rows = false, const std::function<void()>& progress = {});
  // See panel_refresh_deferral_depth_. Pairs must nest; the outermost end runs what was asked
  // for, the Layers panel first (retiring its old rows when `retire_automation_rows` or a
  // deferred call asked to).
  void begin_deferred_panel_refreshes();
  // `changed_rows`: the only layers whose rows the deferred edits changed (the batch text
  // passes: each edit is one layer's own text, and the active layer is back where it was). A
  // few such rows are rebuilt in place and the rest of the panel is left alone; more than
  // kLayerRowsReplacedInPlaceLimit of them, or a row that cannot be replaced in place (a
  // filter is on, the rows no longer match the tree), rebuilds the panel once (GitHub #804).
  void end_deferred_panel_refreshes(bool retire_automation_rows = false,
                                    const std::vector<LayerId>* changed_rows = nullptr);
  // A row replaced in place also restyles and remeasures every row, so past a handful of rows
  // one rebuild is the cheaper refresh.
  static constexpr std::size_t kLayerRowsReplacedInPlaceLimit = 8;
  [[nodiscard]] std::uint64_t layer_list_rebuild_count() const { return layer_list_rebuild_count_; }
  // One Layers panel row's inputs, shared by the rebuild and the incremental insert.
  struct LayerListRowSpec {
    QListWidgetItem* item{nullptr};
    const Layer* layer{nullptr};
    int depth{0};
    bool ancestors_visible{true};
    bool group_expanded{true};
    LayerLockFlags ancestor_lock_flags{kLayerLockNone};
    bool row_clipped{false};
    bool background_row{false};
  };
  // A row whose widget waits for the event loop (GitHub issue 853): a document switch builds
  // the widgets of the rows in and near the view at once and the rest a few at a time, the
  // rows in view first, so a return to a document with many layers shows at once. Every
  // other rebuild builds all its rows; any rebuild drops the rows still waiting.
  struct DeferredLayerRow {
    QPersistentModelIndex index;
    LayerId layer_id{0};
    int depth{0};
    bool ancestors_visible{true};
    bool group_expanded{true};
    LayerLockFlags ancestor_lock_flags{kLayerLockNone};
    bool row_clipped{false};
    bool background_row{false};
  };
  // Builds waiting row widgets: those in or near the view, or (all_rows) every one; with
  // rows left, schedules the next pass for the next event-loop turn.
  void build_deferred_layer_rows(bool all_rows);
  [[nodiscard]] QString layer_list_item_tooltip(const LayerListRowSpec& row) const;
  QListWidgetItem* make_layer_list_item(const LayerListRowSpec& row, std::optional<LayerId> active);
  QWidget* make_layer_list_row_widget(const LayerListRowSpec& row, std::optional<LayerId> active,
                                      LayerEditTarget edit_target, std::optional<LayerId> session_layer);
  // One spec per row the panel shows for the active document, in list order, the items still
  // null. `included` holds the layers an active filter lists; null means no filter.
  [[nodiscard]] std::vector<LayerListRowSpec> layer_list_row_specs(const std::set<LayerId>* included);
  // Brings the rows in line with session().collapsed_layer_groups after folders opened or
  // closed: removes and adds only those folders' child rows and turns their arrows, so every
  // other row keeps its widget. False, changing nothing, when the rows no longer match the
  // layer tree or a filter is on (a full refresh_layer_list is due).
  bool update_layer_rows_for_folder_toggle();
  // Adds the rows for freshly duplicated layers without rebuilding the panel; false when
  // the copies need a full refresh_layer_list instead (GitHub issue 402).
  bool insert_duplicated_layer_rows(const std::vector<LayerId>& copy_ids_top_to_bottom);
  // Rebuilds one layer's row (item text, tooltip, size and row widget) where it stands, for an
  // edit that changed only that layer: a text session's commit or cancel. False, changing
  // nothing, when the rows no longer match the layer tree (a full refresh_layer_list is due).
  bool replace_layer_row_in_place(LayerId id);
  [[nodiscard]] std::uint64_t layer_row_replace_count() const { return layer_row_replace_count_; }
  // The end of a text session on an existing layer: its row in place when it can, else the
  // whole panel. A full rebuild of a few hundred rows takes most of a second (issue 778).
  void refresh_text_session_layer_row(std::optional<LayerId> layer_id);
  void refresh_layer_thumbnails();
  // Revision-keyed thumbnail pixmaps for the ACTIVE document's layer rows.
  // refresh_layer_list() destroys and rebuilds every row widget, so without
  // this cache each rebuild (add layer, undo, reorder...) re-rendered every
  // layer's thumbnail from its full pixel buffer. Safe because layer revisions
  // are app-globally unique (core/layer.cpp) - a value can never name two
  // different contents. Cleared on document switches; pruned against the layer
  // tree by refresh_layer_thumbnails. The canvas extent is part of the key
  // because thumbnails preview a layer inside the document rect: growing the
  // canvas reshapes a small layer's thumbnail without touching its revision.
  // Both tiles key on the layer's RENDER revision: thumbnails are
  // document-positioned, and a pure move bumps only the render revision
  // (translation-clean commits). Over-invalidation vs content_revision is
  // fine; the tiles re-render from a 28 px sampling walk.
  struct LayerThumbnailCacheEntry {
    std::uint64_t content_render_revision{0};
    // The content tile was drawn with the missing-font badge (left out while a session edits
    // the layer, GitHub issue 178).
    bool content_font_badge{true};
    std::int32_t document_width{0};
    std::int32_t document_height{0};
    QPixmap content;
    std::uint64_t mask_render_revision{0};
    QPixmap mask;

    // The extent is shared by both tiles, so it is retired once for both
    // before either getter consults its own revision. Retiring it inside each
    // getter would let the pair clear each other on every row build.
    void retire_for_extent(std::int32_t width, std::int32_t height) {
      if (document_width == width && document_height == height) {
        return;
      }
      document_width = width;
      document_height = height;
      content = {};
      mask = {};
    }
  };
  [[nodiscard]] QPixmap cached_layer_content_thumbnail(const Layer& layer, int document_width,
                                                       int document_height);
  [[nodiscard]] QPixmap cached_layer_mask_thumbnail(const Layer& layer, int document_width,
                                                    int document_height);
  // The layer thumbnail cache follows the active document (GitHub issue 853): a document
  // switch parks the outgoing session's tiles and takes back the incoming one's, so a return
  // to a document draws its rows from tiles it already made. Layer ids restart per document,
  // so tiles never cross sessions. An empty cache never replaces a parked one.
  void park_layer_thumbnail_cache(std::int64_t session_id);
  void restore_layer_thumbnail_cache(std::int64_t session_id);
  // Drops every session's tiles: a shape input the revision keys do not track changed
  // (theme colors, tile size, zoom to content).
  void clear_all_layer_thumbnail_caches();
  // Crop for the zoom-thumbnails-to-content preference; nullopt (document
  // mapping) while the preference is off.
  [[nodiscard]] std::optional<Rect> layer_thumbnail_crop(const Layer& layer) const;
  void refresh_layer_controls();
  void refresh_channel_panel();
  [[nodiscard]] QPixmap cached_channel_thumbnail(const DocumentChannel& channel);
  // Channel visibility (docs/channels.md): the Channels panel's eyes and Ctrl+2 to Ctrl+6.
  void toggle_channel_eye(ChannelPanel::RowKind kind);
  void show_channel_by_shortcut(int slot);
  // True when Ctrl+3 to Ctrl+6 pick ink plates (a CMYK Proof document with plates listed).
  [[nodiscard]] bool channel_shortcuts_pick_inks() const;
  // Puts the channel view actions' current keys on the Channels rows they pick.
  void refresh_channel_row_shortcuts();
  void apply_channel_view_change(ChannelViewChange change);
  [[nodiscard]] QString channel_view_names(ChannelView view) const;
  // The Composite, component and ink plate rows' thumbnails, sampled from the canvas's
  // current composite. False while that composite is not current yet.
  bool refresh_derived_channel_thumbnails();
  void schedule_derived_channel_thumbnails();
  [[nodiscard]] QPixmap cached_path_thumbnail(const patchy::DocumentPath& path, int document_width,
                                              int document_height);
  void create_alpha_channel();
  QAction* save_selection_action_{nullptr};
  QAction* load_selection_action_{nullptr};
  void refresh_saved_selection_actions();
  void load_saved_selection_dialog();
  void save_selection_as_channel();
  void load_channel_as_selection();
  // `operation`: 0 replaces the selection, 1 adds, 2 subtracts, 3 intersects (a Ctrl-click with
  // Shift, Alt, Shift+Alt; combine_selection_coverage's operations).
  void load_channel_as_selection(ChannelPanel::RowKind kind, ChannelId id, int operation = 0);
  // A channel row's 8-bit values as the panel shows them (`gray`) and, for component and
  // ink plate rows when asked, the colored RGBA form New Layer from Channel Color uses.
  struct ChannelRowPixels {
    PixelBuffer gray;
    PixelBuffer color;
    QString name;
  };
  [[nodiscard]] std::optional<ChannelRowPixels> channel_row_pixels(ChannelPanel::RowKind kind, ChannelId id,
                                                                   bool with_color);
  void new_layer_from_channel(bool in_color);
  void rename_active_channel();
  void invert_active_channel();
  void delete_active_channel();
  void reorder_channels_from_panel(std::vector<ChannelId> order);
  [[nodiscard]] DocumentChannel* selected_panel_channel() noexcept;
  [[nodiscard]] const DocumentChannel* selected_panel_channel() const noexcept;
  void refresh_edit_target_chip();
  void restore_channel_target_after_document_reset(LayerEditTarget target,
                                                   std::optional<ChannelId> channel_id,
                                                   MaskDisplayMode display_mode);
  void refresh_document_info();
  // The status-bar document info field (issues 202 and 206): cheap, called from
  // refresh_document_info, the image mode and bit-depth refreshes and bar resizes.
  void refresh_status_document_info();
  void refresh_status_selection_info();
  // Blocking refusals (the requested action did NOT happen) go through here so
  // the status bar flashes red and keeps a warning icon; plain
  // statusBar()->showMessage stays the path for informational text.
  void show_status_error(const QString& text);
  // A file's import notes after an open or reopen: the first note plus
  // "(+N more import notes)", flashed in the yellow notice colors (GitHub issue 487).
  // The note belongs to the active session (set_session_import_status_note).
  void show_import_notes_status(const QStringList& notices);
  // Stores a session's status bar note (GitHub issue 781: the note follows its tab) and
  // shows it when that session is the active one; empty notices drop the note. It shows
  // once: leaving its tab after it has been seen drops it (issue 853).
  void set_session_import_status_note(DocumentSession& target_session, const QStringList& notices);
  // The status bar shows the active session's import note, and loses a note that belongs
  // to another one. Other messages are left alone.
  void sync_import_note_status();
  // The end of an open batch: when the tab left active is clean and the status bar is
  // empty, names the first file of the batch that has a note.
  void show_open_batch_import_note();
  // A dialog (the Import Notes box) has just shown this session's notes, so the batch's
  // status bar line does not name the file again. Its own tab keeps the note.
  void forget_open_batch_import_note(std::int64_t session_id);
  void update_canvas_info(CanvasInfoState info);
  void choose_primary_color();
  void choose_secondary_color();
  void choose_text_color();
  void show_color_panel(bool foreground);
  // Window > Foreground Color: closes the Foreground Color window when it is open, whatever has
  // the keyboard; otherwise opens it as a click on the foreground chip does.
  void toggle_foreground_color_window();
  [[nodiscard]] bool foreground_color_window_open() const;
  // The entry's check mark (the window is showing) and enabled state: opening needs a document
  // and no edit lock, closing an open window needs neither.
  void refresh_foreground_color_window_action();
  void swap_colors();
  void default_colors();
  void refresh_color_buttons();
  void refresh_text_color_button();
  void edit_gradient_stops();
  void choose_gradient_preset();
  void apply_gradient_preset_entry(const GradientLibraryEntry& entry);
  // Previous Preset / Next Preset (GitHub issue 543): steps the active tool's preset list
  // (the brush Preset combo or the gradient presets), wrapping at the ends. With to_end,
  // First Preset / Last Preset (issue 645): -1 picks the first entry, 1 the last.
  void step_active_tool_preset(int direction, bool to_end = false);
  // Brush Tool: Pencil/Ink/Airbrush Preset (GitHub issue 645): the Brush tool with that built-in preset.
  void activate_brush_preset_tool(const QString& preset_id);
  void refresh_gradient_controls_from_canvas();
  [[nodiscard]] QColor current_text_color() const;
  void load_tool_settings();
  void save_tool_settings() const;
  // Restart the debounce so the live tool-option sliders flush to disk once,
  // after the drag settles, instead of on every intermediate value.
  void schedule_save_tool_settings();
  // Red Eye options-bar values: stored on the window, applied to every canvas, saved.
  void set_red_eye_pupil_size(int percent);
  void set_red_eye_darken_amount(int percent);
  void sync_red_eye_controls();
  // Color Replacement options-bar values (GitHub issue 720): stored on the window, applied to
  // every canvas, saved. apply_ pushes the mirrors to the active canvas after a control changed.
  void apply_color_replace_settings();
  void sync_color_replace_controls();
  // Background Eraser and Magic Eraser options-bar values (GitHub issue 727): the same
  // pattern, one apply_ and one sync_ for both tools.
  void apply_eraser_tool_settings();
  void sync_eraser_tool_controls();
  // Writes only tools/activeTool: a tool picked with no document open (no canvas for
  // save_tool_settings to read, or the startup load still pending).
  void save_active_tool_setting() const;
  // The Type tool's font and style on the next launch (GitHub issue 884, docs/tool-options.md).
  // remember_ stores the pair and is called only where the user chose it: a pick in the options
  // bar, Find Matching Font, Ctrl+B / Ctrl+I taking a real face, and new text committed in it.
  // Never from the bar alone, which also mirrors the layers of opened files. A family this
  // computer lacks, a script's edits and the stress test store nothing.
  void remember_type_font(const QString& family, const QString& style) const;
  // Shows the stored pair in the options bar, the default font when it is not usable.
  void show_startup_type_font(bool use_stored);
  [[nodiscard]] BrushToolSettings& active_stored_brush_settings();
  void stash_active_brush_settings();
  // The foreground/background pair is application-wide (GitHub issue 339): canvases hold
  // working copies, the window holds the pair the home screen, the next document and the
  // next launch see. Stash reads canvas_'s copy back; apply hands the pair to canvas_.
  void stash_active_colors();
  void apply_active_colors_to_canvas();
  void load_color_settings();
  void save_color_settings() const;
  void apply_active_brush_settings_to_canvas();
  void apply_pattern_stamp_settings_to_canvas(CanvasWidget* canvas);
  void refresh_pattern_stamp_pattern_combo();
  void set_eraser_brush_settings_active(bool active);
  void sync_text_options_from_active_editor();
  // With no session open the options bar mirrors the active text layer (family, size, face,
  // smoothing), so a pick is always a real change and edits start from what the layer uses.
  void sync_text_options_from_active_layer();
  // The options-bar slots: a live session applies to its selection (or the whole object with
  // a bare caret); with no session the change goes to every selected text layer through
  // apply_text_character_edit. The `_to_editor` helpers hold the per-editor work.
  void apply_text_family_to_active_editor();
  void apply_text_family_to_editor(QTextEdit& editor, const QString& family);
  void apply_text_size_to_active_editor();
  void apply_text_size_to_editor(QTextEdit& editor, std::optional<double> points);
  // Ctrl+B / Ctrl+I during a text session: select the family's real Bold/Italic face when it
  // ships one, toggle the faux bold / faux italic character property when it does not
  // (Photoshop's fallback). A second press always turns the axis off, faux included.
  void toggle_text_bold_face();
  void toggle_text_italic_face();
  // The text editor's own formatting keys (text_edit_keys.hpp, docs/text-edit-keys.md). The steps
  // are relative: every run of the selection, or of the whole text with nothing selected, moves
  // from its own value. A leading or tracking step of 0 is automatic leading and tracking 0.
  void run_text_edit_key(QTextEdit& editor, TextEditKey key);
  void step_text_size(QTextEdit& editor, double points);
  void step_text_leading(double points);
  void step_text_tracking(int step);
  void step_text_baseline_shift(double points);
  // The gap at the caret, 1/1000 em; the new number shows in the status bar.
  void step_text_kerning(int step);
  // `points` in editor pixels, the unit a session keeps the leading and the baseline shift in.
  [[nodiscard]] double text_editor_pixels_from_points(const QTextEdit& editor, double points) const;
  // Ctrl+Enter with a text layer active: opens it with all its text selected, as a double-click on
  // its thumbnail does. False when the active layer is no text layer.
  bool edit_active_text_layer();
  void apply_text_color_to_active_editor();
  void apply_text_color_to_editor(QTextEdit& editor, QColor color);
  // An options-bar pick during a live session hands the keyboard back to the editor, as
  // Photoshop does, so the next keystroke types (replacing a still-selected "Type"
  // placeholder) instead of landing on the control or a tool shortcut (GitHub issue 175).
  void return_keyboard_to_text_editor();
  // The Character and Paragraph panels follow the same rule: Enter in a field, a checkbox
  // click or a combo pick hands the keyboard back to a live session.
  void return_keyboard_after_text_panel_edits(QWidget& panel);
  // Keyboard focus in the Options bar (GitHub issues 439, 440), called from the application
  // event filter: Enter in a field commits it and Esc drops the edit, then the keyboard goes
  // back to the canvas (or a live text session) so tool keys work again; a control reached
  // with Tab carries kOptionsBarKeyboardFocusProperty, which its QSS focus outline keys on.
  // A click on an empty part of the bar, the tool palette or the document tab strip hands the
  // keyboard back too, and so does the Font list when it closes (GitHub issue 890).
  bool handle_options_bar_focus_event(QObject* watched, QEvent* event);
  // Queued, so the press or popup that asks for it is over first; dropped when `control`, the
  // bar control that has the keyboard, has given it up by then or a popup or question is open.
  void queue_keyboard_return_from_options_bar(QWidget* control);
  void return_keyboard_from_options_bar();
  // The text color panel is live; with no session each change would commit every selected
  // layer, so the layer edit waits for the picker to settle on `color`.
  void apply_text_color_to_selected_layers_debounced(QColor color);
  void apply_primary_color_to_active_text_editor(QColor color);
  void apply_text_smoothing_to_active_editor();
  void apply_text_smoothing_to_editor(QTextEdit& editor, int text_anti_alias);
  // The anti-alias the Type tool shows (the session's or the active text layer's, else the next
  // new layer's, saved as tools/textSmoothing). show_ only mirrors it (Character panel list);
  // choose_ is a user pick from the panel or Type > Anti-Alias: it applies, saves and mirrors.
  [[nodiscard]] int text_anti_alias_value() const { return text_anti_alias_; }
  void show_text_anti_alias(int value);
  void choose_text_anti_alias(int value);
  // The options bar's Bold, Italic and Underline (faux bold, faux italic, underline: the
  // Character panel's toggles), Justify and RTL follow the session or the target text layer.
  void sync_text_options_bar_toggles();
  // Justify on top of L / C / R (GitHub issue 673): pressing L, C or R keeps justify on and
  // changes the last line; the Justify toggle switches between plain and justified.
  void apply_text_alignment_base_from_options_bar(const QString& base);
  void apply_text_justify_from_options_bar(bool on);
  // The alignment the controls show for the session's caret paragraph or the target layer's
  // first one: the side the lines stand on, plain for point text and text on a path.
  [[nodiscard]] QString current_text_alignment_name() const;
  // False for point text and text on a path: one line, so no justify choice.
  [[nodiscard]] bool current_text_justify_available() const;
  // Applies an alignment a control shows (a side) to the paragraphs the selection touches,
  // each stored by its own direction; apply_text_alignment_to_editor takes the stored name.
  void apply_shown_text_alignment_to_editor(QTextEdit& editor, const QString& alignment);
  // `alignment` is a paragraph alignment name (text_document.hpp: left ... justifyAll).
  void apply_text_alignment_to_active_editor(const QString& alignment);
  void apply_text_alignment_to_editor(QTextEdit& editor, const QString& alignment);
  void sync_text_alignment_buttons_from_editor();
  // Vertical type (options-bar toggle / layer context menu): a live session re-lays out, the
  // selected text layer converts through a hidden session, otherwise the next new layer takes
  // it. Paragraph direction works the same way (auto / left-to-right / right-to-left).
  void apply_text_orientation(bool vertical, bool remember_default = true);
  void apply_text_direction_to_active_editor(Qt::LayoutDirection direction);
  void sync_text_orientation_controls_from_editor();
  // Photoshop's Warp Text: opens the style/bend/distortion dialog for the active
  // text layer (committing any open inline edit first) with live preview; OK is one
  // undo step, Cancel restores the pre-dialog pixels and metadata.
  void request_warp_text_dialog();
  // False when the dialog never opened (no text layer, locked pixels, faux bold).
  bool run_warp_text_dialog_on_active_layer();
  // Character changes apply to the inline selection, or the selected text layer
  // through a hidden session committed immediately without an unwarped preview.
  void open_text_character_dialog();
  void sync_text_character_dialog_from_editor();
  // Every selected unlocked text layer (the active one when nothing is selected); the
  // no-session apply path edits all of them, one hidden session each, as ONE "Type" undo
  // step. `text_character_target_layer` is the first of them (the panel reads it back).
  [[nodiscard]] std::vector<LayerId> text_character_target_layer_ids() const;
  [[nodiscard]] const Layer* text_character_target_layer() const;
  // `chosen_family`: the edit sets this family, so layers in a missing font open in it, unasked.
  void apply_text_character_edit(const std::function<bool(QTextEdit&)>& edit, const QString& chosen_family = {});
  // Type > Resolve Missing Fonts (GitHub issue 169), also shown after an interactive open
  // when imports/showMissingFontsDialog allows (`on_open`). Lists every family the active
  // document's text layers name but cannot draw, and replaces each one the user maps to an
  // installed family in every text layer that uses it, as one undo step.
  void show_resolve_missing_fonts_dialog(bool on_open = false);
  // The question before an edit of imported text whose fonts cannot draw it (issues 177, 463 and
  // 844): which font to edit it with. `chosen` gets a family for each font listed that is still
  // missing, by text_font_replacement_key. False when the user cancelled.
  [[nodiscard]] bool confirm_missing_font_text_edit(const QStringList& missing_fonts,
                                                    const QStringList& glyphless_fonts, const QString& text,
                                                    QHash<QString, QString>& chosen);
  // Never a question for automation: the CLI, --headless, the MCP connector and any running script
  // but an artist's manual-edit pause substitute without asking.
  [[nodiscard]] bool missing_font_questions_allowed() const;
  // A script or an unattended run is making the edits. A paused script's manual edits are the
  // user's own.
  [[nodiscard]] bool automation_is_editing() const;
  // The same question once for an edit of several layers, before its first session. The answer holds
  // until drop_text_pass_fonts. False when the user cancelled.
  [[nodiscard]] bool choose_fonts_for_text_pass(const std::vector<LayerId>& targets);
  void set_text_pass_fonts(QHash<QString, QString> fonts);
  void drop_text_pass_fonts();
  // The bar's font picked again while the selected text layers have another one.
  void reapply_text_family_to_layers();
  // How many families the dialog above would list for the active document (0 without one).
  [[nodiscard]] int active_document_missing_font_count() const;
  // One open document's missing families as text_font_replacement_key writes them, so families
  // of several documents compare; empty for a session that is not open.
  [[nodiscard]] QStringList session_missing_font_keys(std::int64_t session_id) const;
  // The replacement pass behind the dialog: keys are text_font_replacement_key(missing),
  // values the installed family. Returns the number of layers changed; locked layers are
  // skipped and counted in `skipped_locked`.
  int resolve_missing_fonts(const QHash<QString, QString>& replacements, int* skipped_locked = nullptr);
  // Type > Replace All Missing Fonts (GitHub issue 686): resolve_missing_fonts with the dialog's
  // recommended substitute for each missing family and the default text family for a family with
  // no recommendation; no dialog. A symbol font with no installed copy keeps its name, as its
  // dialog row starts unticked.
  void replace_all_missing_fonts();
  // The pass Resolve Missing Fonts and Update All Text Layers share: one hidden session per
  // layer of `targets`, each committed through the normal path as if edited, all under one
  // `undo_label` step. text_font_replacements_ (when set by the caller) picks the faces.
  // With `edit`, each session is changed by it before the commit, and a layer it returns false
  // for is left as it was. `take_snapshot` off skips the undo step (a script took its own).
  // The options bar ends up showing the selected text layer, or what it showed before the pass
  // when there is none (GitHub issue 816).
  int commit_text_layers_in_hidden_sessions(const std::vector<LayerId>& targets, const QString& undo_label,
                                            const std::function<bool(QTextEdit&)>& edit = {},
                                            bool take_snapshot = true);
  // Edit > Find and Replace Text... (GitHub issue 804; docs/text-find-replace.md,
  // main_window_find_replace_text.cpp). The window stays open beside a Type session, like the
  // Character panel.
  void open_find_replace_text_dialog();
  // The text layers a search covers, in Layers panel order (top first): every one in the
  // document, or the selected ones with the text layers inside selected groups.
  [[nodiscard]] std::vector<LayerId> find_replace_text_layers(bool selected_layers_only) const;
  // Replace All: every match in the unlocked layers of `layers`, through one hidden session per
  // layer with a match, as one "Replace Text" undo step (`take_snapshot` off: none, the caller
  // took its own). A replacement takes the format of the first character it replaces. An open
  // session is committed first.
  TextReplaceCounts replace_text_in_layers(const QString& find, const QString& replacement,
                                           const TextFindOptions& options, const std::vector<LayerId>& layers,
                                           bool take_snapshot = true);
  // Find Next and Find Previous: selects the next match in a Type session, moving to the next
  // layer with a match (wrapping) when the current one has no more. Returns the status line.
  QString find_text_step(const FindReplaceTextState& state, bool forward, bool* found = nullptr);
  // Replace: changes the match the session has selected (when the selection is one), then
  // finds the next. Returns the status line.
  QString replace_found_text(const FindReplaceTextState& state);
  // Opens a Type session on the layer for a search, ending any other session first.
  QTextEdit* open_text_session_for_find(LayerId id);
  // Ends the open session before a search moves on: a session the search opened itself and
  // nothing changed is dropped (the layer keeps its pixels and History gets no step); any
  // other session is committed.
  void end_text_session_for_find();
  // Whether the session was changed since it opened (typing, formatting, a replace).
  [[nodiscard]] bool text_editor_has_changes(const QTextEdit* editor) const;
  // Selects [start, start + length) in the session and scrolls the view to it when it is
  // outside the view area.
  void select_found_text(QTextEdit& editor, int start, int length);
  // Type > Update All Text Layers (issue 686): every text layer whose fonts are installed goes
  // through a hidden session and the normal commit with no change, so Patchy re-lays it out,
  // re-renders it and writes its own text data on the next save. One undo step; locked layers
  // and layers with a missing font are skipped and counted on the status bar. Returns the
  // number of layers updated.
  int update_all_text_layers();
  // Type > Paste Lorem Ipsum (issue 686): inserts the placeholder paragraph at the caret of the
  // open session, else appends it to every selected editable text layer, else makes a new
  // paragraph text layer at the view center from the Type tool options. One undo step.
  void paste_lorem_ipsum();
  // Type > Recognize Text (OCR)... and Type > Copy Text from Image (main_window_ocr.cpp,
  // docs/ocr.md "Type menu commands"). The first asks what to read and what to make of it;
  // the second reads the selection (else the active layer, else the image) with the stored
  // engine and language and copies the text, opening the dialog only when no engine can run.
  void recognize_text();
  void copy_text_from_image();
  // Type > Find Matching Font... (main_window_ocr.cpp, docs/font-matching.md).
  void find_matching_font();
  // Find Matching Font's Create Text Layer (docs/font-matching.md, "Create Text Layer"), after
  // the pick became the Type tool's font: a point text layer in that face over the selected
  // line, whose selection starts at `selection_origin`. With the text the user typed it is made
  // whole, as one undo step. Without text (Read Text filled the field: that text never leaves
  // the dialog) an empty text session opens there for the user to type. Lives in
  // main_window.cpp with the text metadata writers it needs.
  void create_matched_font_text_layer(QPoint selection_origin, const FindMatchingFontChoice& picked);
  // Chosen with nothing selected, the command waits for one box with the marquee, then opens.
  // Another tool, document or a Deselect ends the wait.
  bool find_matching_font_waits_{false};
  QAction* find_matching_font_action_{nullptr};
  [[nodiscard]] RecognizeTextDialogContext recognize_text_context();
  void run_recognize_text_choice(const RecognizeTextChoice& choice);
  // Sets a box session's frame height to its laid-out text, centered on document row
  // `center_y` (Paste Lorem Ipsum's new layer).
  void fit_text_editor_box_height_to_text(QTextEdit& editor, int center_y);
  // The layer a visible (not hidden, not finished) text session is editing. That session has
  // already moved the layer's missing fonts onto installed faces, so the layer panel stops
  // flagging it while the session is open (GitHub issue 178).
  [[nodiscard]] std::optional<LayerId> live_text_session_layer_id() const;
  // GitHub issue 185, Photoshop's warning before a transform: when any of `ids` is imported type
  // whose font is missing (text_transform_keeps_missing_font_pixels), asks whether to transform its
  // saved pixels (the layer keeps naming the font). False means Cancel. Unattended runs never ask.
  [[nodiscard]] bool confirm_missing_font_transform(const Document& document, const std::vector<LayerId>& ids);
  // The family new type starts in: an installed one, never a missing name. A missing family the
  // combo was set to (mirroring a layer that uses it) has no row, so the combo stays parked on
  // another row while currentFont() still names the missing one (GitHub issue 180); the closed
  // control names the missing family (issue 652), and new type takes the parked row.
  [[nodiscard]] QString text_options_bar_family() const;
  // Mirrors `family` into the options-bar combo (signals blocked) and marks it missing there when
  // this computer lacks it (GitHub issue 652).
  void show_text_family_in_options_bar(const QString& family);
  void apply_text_character_leading_to_active_editor();
  // "Fit lines to width" (docs/text-fit-lines.md) for the open edit or the selected layers; what the change
  // leaves out stays. One undo step, and a plain message where the setting cannot apply.
  void apply_text_fit_lines(const TextFitLinesChange& change);
  // The same for one session. False when it was refused; the message goes to `refusal`, or to the status bar.
  bool apply_text_fit_lines_to_editor(QTextEdit& editor, const TextFitLinesChange& change,
                                      QString* refusal = nullptr);
  // The switch of the Type menu: on, or off when the text has it.
  void toggle_text_fit_lines();
  // The setting of the text the panels show; empty without one.
  [[nodiscard]] std::optional<TextFitLines> shown_text_fit_lines() const;
  void apply_text_character_tracking_to_active_editor();
  void apply_text_character_baseline_shift_to_active_editor();
  // Kerning (docs/text-tool-panels.md, "Kerning"): a number, or the font's own without one. In an open
  // edit it is for the gap at the caret or for every selected letter, else for the selected layers.
  void apply_text_character_kerning(std::optional<int> number);
  // `session` is the open edit; without one the field shows `layer_text`, the first selected layer's.
  void sync_text_character_kerning(const QTextEdit* session, const QTextDocument* layer_text);
  // One of the two glyph scales; every letter keeps its other one.
  void apply_text_character_glyph_scale_to_active_editor(bool vertical);
  // A panel field shows the first selected letter's (or paragraph's) value. That value typed again is
  // meant for the ones that have another, but the field sees no change and reports none: `apply` then
  // runs at Enter or focus loss, if `differ` says there is something to change. Call it before
  // connecting the field's own valueChanged slot.
  void apply_text_value_typed_again(QAbstractSpinBox& spin, std::function<bool()> differ, std::function<void()> apply);
  // The texts a panel edit changes, each with the range it covers: the open session's selection (an
  // empty range at a bare caret), or the whole of every selected text layer.
  void visit_text_under_panel_edit(const std::function<void(const QTextDocument&, int, int)>& visit) const;
  [[nodiscard]] bool edited_letters_differ(const std::function<double(const QTextCharFormat&)>& value_of) const;
  [[nodiscard]] bool edited_paragraphs_differ(const std::function<double(const QTextBlockFormat&)>& value_of) const;
  void apply_text_character_faux_bold_to_active_editor(bool faux_bold);
  void apply_text_character_faux_italic_to_active_editor(bool faux_italic);
  void apply_text_character_rotate_roman_to_active_editor();
  // One of the Character panel's style toggles: 0 All Caps, 1 Small Caps, 2 Superscript,
  // 3 Subscript, 4 Underline, 5 Strikethrough, 6 Ordinals, 7 Fractions, 8 Standard Ligatures,
  // 9 Contextual Alternates, 10 Discretionary Ligatures, 11 Swash, 12 Stylistic Alternates,
  // 13 Titling Alternates. The two caps and the two baselines exclude each other, as in Photoshop.
  void apply_text_character_style_to_active_editor(int style, bool on);
  // Paragraph panel (alignment, indents, spacing): the same live-session-or-selected-layers
  // model as the Character panel. Metrics are paragraph-level, so a bare caret edits its
  // paragraph and the no-session path edits every paragraph of each selected layer.
  void open_text_paragraph_dialog();
  void sync_text_paragraph_dialog_from_editor();
  void apply_text_paragraph_alignment_from_dialog();
  // `changed` is the field the value came from: the paragraphs keep their other metrics.
  void apply_text_paragraph_metrics_to_active_editor(const QObject* changed);
  // The panel's list controls: a style or a level for the paragraphs under edit, or a start number for
  // the first numbered one of them (0 takes it off every one). The two buttons turn
  // their kind of list on, or off when every one of the paragraphs has it.
  void apply_text_list_to_active_editor(std::optional<TextListStyle> style, std::optional<int> level,
                                        std::optional<int> start = std::nullopt);
  void toggle_text_list_in_active_editor(bool numbered);
  // The caret is behind a mark typed at the start of its paragraph and a space: takes both out and gives
  // the paragraph the mark's list, as the panel would (docs/text-lists.md, "Lists from typed marks").
  void start_typed_text_list(QTextEdit& editor, TextListStyle style);
  // `metrics` for the paragraphs under edit: the live session's, or every one of the selected layers'.
  void apply_text_paragraph_metrics(const TextParagraphMetrics& metrics);
  // Merges the metrics (document px) into the block formats under the editor's selection.
  // False when the text refused a list ("Fit lines to width" is on), with the message as above.
  bool apply_text_paragraph_metrics_to_editor(QTextEdit& editor, const TextParagraphMetrics& metrics,
                                              QString* refusal = nullptr);
  // The options-bar font-style picker, the only face control in the bar (like Photoshop).
  // `refresh_text_style_combo` rebuilds the list for a family, keeping `preferred` selected
  // when that family offers it and falling back to the face the caller's bold/italic flags
  // describe; `current_text_style_name` is the selected face ("Demi", "Bold Italic", empty
  // for Regular).
  // A family this computer lacks shows the face its name carries, marked missing (issue 669).
  void refresh_text_style_combo(const QString& family, const QString& preferred,
                                bool fallback_bold = false, bool fallback_italic = false);
  [[nodiscard]] QString current_text_style_name() const;
  [[nodiscard]] QString current_text_family_for_editor(const QTextEdit& editor) const;
  void apply_text_style_to_active_editor();
  void apply_text_style_to_editor(QTextEdit& editor, const QString& style);
  // Re-renders a text layer with `warp` applied (identity = unwarped) and refreshes
  // the warp/transform/raster-status metadata. Returns false when the layer's text
  // cannot be rendered.
  bool apply_text_warp_to_layer(Layer& layer, const patchy::TextWarp& warp);
  // Takes rotation and skew out of a text layer's stored transform and draws the text again,
  // keeping its size and the place of its center (Edit > Transform > Reset Rotation and Skew).
  // Returns the document-space map from the old layer to the new one, for its masks; nullopt
  // leaves the layer as it was (nothing to take out, or the text cannot be drawn).
  // `placed` moves and sizes the layer first (an open Free Transform's box); its center and
  // size then decide, and an upright layer is drawn too.
  std::optional<QTransform> stand_text_layer_upright(Layer& layer, const QTransform& placed = {});
  // Either kind of layer in `document`, linked masks included. On nullopt the document may be
  // half changed: work on a copy, or restore it.
  std::optional<QTransform> stand_layer_upright(Document& document, LayerId id, const CanvasWidget& canvas,
                                                const QString& parent_document_dir, const QTransform& placed = {});
  [[nodiscard]] QString upright_layer_problem_message(const Document& document, LayerId id,
                                                      const QString& parent_document_dir) const;
  void relayout_text_editor(QTextEdit* editor, bool allow_point_auto_expand);
  // "Fit lines to width" (docs/text-fit-lines.md): sizes the session's lines again, outside the user's edits.
  void refit_text_editor(QTextEdit& editor);
  void update_text_editor_handles(QTextEdit* editor);
  void remove_text_editor_handles(QTextEdit* editor);
  // The overflow marker on the bottom right handle (GitHub issue 631): set from a render's
  // hidden_lines, or refreshed from the layout when no live preview renders the session.
  void set_text_editor_hidden_lines(QTextEdit* editor, bool hidden);
  void refresh_text_editor_hidden_lines(QTextEdit* editor);
  QWidget* text_editor_resize_handle_at(QPoint canvas_position) const;
  bool handle_text_editor_resize_event(QWidget* handle, QTextEdit* editor, QEvent* event);
  bool handle_text_editor_transform_overlay_event(QTextEdit* editor, QEvent* event);
  // The corner rotate zones of a box session (#684 follow-up): offered for horizontal box text
  // that is not area, Type Mask or warped text, and on the PSD-frame path only for an unscaled
  // frame.
  bool text_editor_box_rotatable(const QTextEdit& editor) const;
  // The rotate zone under a canvas point: its corner's outward direction on screen (degrees).
  std::optional<double> text_box_rotate_zone_at(QTextEdit& editor, QPointF canvas_point) const;
  // Press in a rotate zone, then the drag (any canvas widget's events): turns the box about its
  // center through the session's transform override; Shift snaps to 15 degrees.
  bool handle_text_box_rotate_event(QTextEdit* editor, QEvent* event);
  void apply_text_box_rotate_drag(QPointF global_position, Qt::KeyboardModifiers modifiers);
  // Resolves left-button clicks and drags inside a flat inline editor through the shared
  // TextLineGeometry instead of QTextEdit's own (zoom-scaled, different) layout.
  bool handle_text_editor_viewport_mouse_event(QTextEdit* editor, QEvent* event);
  // Continues the press that opened a text session as a selection drag (canvas coordinates).
  bool extend_text_entry_selection(QPointF canvas_point, bool begin);
  // Type tool + Ctrl is the temporary Move tool (GitHub issue 216). A Ctrl+press on the open
  // session's own text commits it, drags the layer and reopens the session with its selection;
  // a Ctrl+press on another text layer commits the session like any click off and lets the
  // canvas drag that layer. Ctrl-key shortcuts in the editor are untouched (presses only).
  bool handle_text_ctrl_move_press(QWidget* watched, QMouseEvent* event);
  // Shows the four-way cursor over the inline editor while Ctrl is held (Type tool).
  void apply_text_editor_ctrl_cursor(bool ctrl_held);
  // Reopens a session on text layer `id` with the caret/selection anchor..position and hands it
  // the keyboard (Warp Text and Ctrl+drag commit a live session first).
  void resume_text_editing(LayerId id, std::pair<int, int> selection);
  void mark_text_editor_changed(QTextEdit* editor);
  void schedule_text_editor_preview(QTextEdit* editor);
  void update_text_editor_preview(QTextEdit* editor);
  void remove_text_editor_preview(QTextEdit* editor);
  // Hides the layer being edited, once, when its live preview is ready to take over. Returns
  // the region it vacated so the caller folds it into the same repaint as the replacement.
  QRect hide_text_editor_source_layer(QTextEdit* editor);
  // Puts the edited layer back before its preview is removed, so a session teardown never leaves
  // a frame with neither on screen.
  void restore_text_editor_source_layer(QTextEdit* editor, bool visible);
  std::optional<LayerId> take_provisional_text_layer(QTextEdit* editor);
  void update_text_editor_transform_overlay(QTextEdit* editor);
  void remove_text_editor_transform_overlay(QTextEdit* editor);
  // A flat session's shifted letters outside its box get the overlay for themselves.
  void update_text_editor_flat_letters(QTextEdit* editor);
  void handle_canvas_view_changed(CanvasWidget* canvas);
  [[nodiscard]] bool is_text_option_widget(QWidget* widget) const;
  void apply_transform_controls_from_ui();
  void sync_transform_controls_from_canvas();
  void register_option_action(QWidget* widget, std::initializer_list<CanvasTool> tools);
  [[nodiscard]] bool option_widget_serves_tool(const QWidget* widget, CanvasTool tool) const;
  void register_retranslation(std::function<void()> callback);
  void retranslate_ui();
  void retranslate_bound_children();
  void retranslate_blend_combo();
  void retranslate_brush_preset_combo();
  void retranslate_mixer_combination_combo();
  void retranslate_text_style_combo();
  void sync_mixer_combination_combo();
  void refresh_options_bar();
  void register_document_action(QAction* action);
  // A palette tool or flyout cycle command: live with or without a document (local-008),
  // disabled only while a preview dialog holds the edit lock.
  void register_tool_action(QAction* action);
  // Forget an action that a menu rebuild is about to delete.
  void unregister_document_action(QAction* action);
  void register_document_widget(QWidget* widget);
  void register_hotkey(QAction* action, QString id, QList<QKeySequence> default_shortcuts, QString category = {});
  void register_hotkey(QAction* action, QString id, QKeySequence default_shortcut = {}, QString category = {});
  void update_document_action_state();
  void refresh_convert_for_smart_filters_action_state();
  [[nodiscard]] PreviewDialogEditLock lock_preview_dialog_edits();
  void begin_preview_dialog_edit_lock();
  void end_preview_dialog_edit_lock();
  [[nodiscard]] bool preview_dialog_edit_locked() const noexcept;
  [[nodiscard]] bool document_action_enabled_during_preview_lock(const QAction* action) const;
  // Before a Select command that reads layer pixels (Grow, Similar, Load Layer
  // Transparency) runs under a PreviewSelectionSession: the unfiltered pixels go back first.
  void prepare_preview_selection_sampling();
  bool show_preview_dialog_edit_lock_message();
  void sync_brush_controls_from_canvas();
  // Whether Patchy remembers recent files and folders (Preferences > Application, GitHub issue
  // 877; recent_history.hpp). Reads the store; a change found there is applied to this window
  // at once, wherever it was made. Every place that would record something asks it first.
  bool refresh_remember_recent_files();
  void load_recent_files();
  void set_recent_files_from_stored(QStringList stored);
  bool reload_recent_history();
  void refresh_recent_history();
  void schedule_recent_history_check(bool force);
  void add_recent_file(QString path);
  // Stores the Home Screen grid's thumbnail of a file this window just opened or saved, from
  // the canvas's own composite (GitHub issue 750). Tries again a few times while the first
  // render is still on its way; nothing happens while Recent Files is in list view.
  void capture_recent_thumbnail(const QString& path, int attempt = 0);
  // Deletes the grid's cached pictures (on their worker) when Recent Files is in list view:
  // as Patchy quits, or after the next start in list view when that quit never came. Does
  // nothing while Preferences keeps them (stored_start_panel_keep_thumbnails_in_list_view).
  void delete_recent_thumbnails_for_list_view();
  // File > Open Recent File > Clear Recent Files, and the Home Screen's Clear button, which
  // asks first.
  void clear_recent_files();
  void confirm_clear_recent_files();
  // A renamed file: its entry takes the new path where it stands (no move to the top).
  void replace_recent_file(const QString& old_path, const QString& new_path);
  void rebuild_recent_files_menu();
  // The filter row and scrolling list inside Open Recent File / Open Recent Folder.
  // Rebuilding a menu recreates them, so its filter state resets on every rebuild.
  struct RecentListMenu {
    QMenu* menu{nullptr};
    QAction* filter_action{nullptr};
    QLineEdit* filter_edit{nullptr};
    QListWidget* list{nullptr};
    bool folders{false};
  };
  [[nodiscard]] const QStringList& recent_list_paths(const RecentListMenu& ui) const;
  bool build_recent_list_menu(RecentListMenu& ui, QMenu* menu);
  // The files open in this window: every document's file and every PDF viewer's. Their recent
  // rows get the "open" marker (GitHub issue 787); choosing one switches to it.
  [[nodiscard]] QStringList open_file_paths();
  // Pushes open_file_paths() to the Open Recent File list and the Home Screen's list.
  void refresh_recent_open_marks();
  void apply_recent_list_filter(RecentListMenu& ui, const QString& filter_text, int keep_row = -1);
  bool handle_recent_list_filter_key(RecentListMenu& ui, QKeyEvent& event);
  void open_recent_list_path(const RecentListMenu& ui, const QString& path);
  void open_recent_folder(const QString& dir);
  void load_recent_folders();
  void set_recent_folders_from_stored(QStringList stored);
  void add_recent_folder(QString dir);
  void rebuild_recent_folders_menu();
  void configure_recent_files_context_menu(QMenu* menu);
  void show_recent_file_context_menu(const QPoint& position);
  void show_recent_file_context_menu(QMenu* menu, const QPoint& position);
  void show_start_panel_recent_context_menu(const QString& path, const QPoint& global_position);
  // Shared body of the recent-entry context menu, so the Open Recent menus and the
  // start panel's recent rows always offer the same actions. source_menu is the menu
  // the entry came from, or nullptr for a start-panel row; a menu source is dismissed
  // once the chosen action runs.
  void show_recent_path_context_menu(QWidget* parent, QMenu* source_menu, const QString& path,
                                     bool is_folder, const QPoint& global_position);
  void reveal_path_in_file_explorer(const QString& path, bool is_file);
  // Drops one entry from the stored recent files or folders and refreshes the
  // menus and the start panel (GitHub issue 157). An open Open Recent menu passes
  // rebuild_menus = false: its list refills in place and the menus rebuild on the
  // next File menu open (recent_menus_stale_).
  void remove_recent_path(const QString& path, bool is_folder, bool rebuild_menus = true);
  bool recent_menus_stale_{false};
  // Perspective Planes' Result choice, kept for the next visit.
  bool perspective_write_onto_layer_{false};
  void open_recent_document(QString path);
  QAction* add_tool_action(QToolBar* palette, QActionGroup* group, QString label, CanvasTool tool,
                           QKeySequence shortcut, int cluster);
  // What the Customize Tool Palette dialog lists, read from the palette and the footer.
  [[nodiscard]] ToolPaletteCatalog tool_palette_catalog() const;
  // The palette's right-click menu: Customize Tool Palette..., then the panel list.
  void show_tool_palette_context_menu(const QPoint& global_position);
  // Shows the Layers footer buttons the customization keeps (GitHub issue 199), in its order
  // (GitHub issue 471).
  void apply_layer_footer_visibility();
  // Sizes the Layers footer buttons and their icons for an icon size (GitHub issue 213
  // follow-up; layersPanel/footerIconSize). Does not store it.
  void apply_layer_footer_icon_size(ToolbarIconSize size);
  // The Layers footer buttons' right-click menu: a tick per button, Show All Buttons and
  // Customize Tool Palette... on its Layers Panel tab.
  void show_layer_footer_menu(const QPoint& global_position);
  // Rebuilds the History panel from the active session's stacks (oldest state
  // at the top, current state highlighted, redone-away future states dimmed),
  // or clears it when no session is active.
  void refresh_history_panel();
  // Clears both stacks and seeds the first state's label/id; replaces the old
  // per-site "clear stacks + clear panel" blocks at document-creation sites.
  void initialize_session_history(DocumentSession& target_session, QString initial_label);
  void handle_history_row_clicked(QListWidgetItem* item);
  // Photoshop-style jump: restores the state with this id from either stack
  // (multi-step undo/redo in one hop); unknown or current ids only re-sync the
  // panel highlight.
  void jump_to_history_state(std::int64_t state_id);
  void show_history_context_menu(const QPoint& position);
  // Opens the state as a new document tab. The value copy of the snapshot IS
  // the deep copy (copy-on-write pixels), so edits cannot leak between the
  // documents.
  void open_history_state_as_new_document(std::int64_t state_id);
  // Duplicate Document (the document tab menu and Image): a new tab with an independent
  // copy of that session's document, its undo history and its selection. The copy has no
  // file, so Save asks for a name, and it starts modified (docs/document-tabs.md).
  void duplicate_document_session(std::int64_t session_id);
  // "photo.psd" -> "photo copy.psd", then "photo copy 2.psd" while a tab has that name.
  [[nodiscard]] QString duplicate_document_title(const DocumentSession& source) const;
  // Centralized undo-stack push: cap eviction, redo clear, coalescing reset,
  // and the label/id handoff from the live state to the stored snapshot.
  void record_history_push(DocumentSession& target_session, DocumentSession::HistoryState state,
                           QString action_label);
  // Evicts the oldest undo states across ALL sessions until the COW-aware
  // marginal history byte total fits history_memory_budget_bytes(). Pointer
  // walks only (never touches pixel data); keeps at least
  // kMinUndoStatesUnderPressure undo states per session. Redo stacks are
  // counted but never evicted (every push already clears redo).
  void enforce_history_memory_budget(const DocumentSession& push_target);
  // What the canvas must recomposite after one or more history rotations:
  // `full` once any step could not be region-diffed, else the union of the
  // steps' changed document areas (empty: pixels identical).
  using HistoryRefreshRegion = patchy::ui::HistoryRefreshRegion;
  // One data-only history rotation (no canvas or UI work, so jumps can loop it).
  // live_selection enters holding the live document's selection and exits
  // holding the restored state's selection. A whole-document state swaps
  // documents; a stroke-patch state writes its pixels into the live document
  // in place. Either way `changed` accumulates the repaint need.
  void rotate_history_state(DocumentSession& target_session, bool backward,
                            SelectionSnapshot& live_selection, HistoryRefreshRegion& changed);
  // Shared canvas/panel refresh after undo/redo/jump rotations on the active
  // session, repainting only `changed`.
  void apply_history_restore_tail(DocumentSession& active_session, const HistoryRefreshRegion& changed,
                                  SelectionSnapshot restored_selection,
                                  const QString& status_message);
  // Per-stroke history (docs/performance-strokes.md, "History"). Begin remembers the
  // snapshot a paint stroke just pushed; Finish shrinks that snapshot to a
  // StrokePatch covering the stroke's bounds when the stroke changed nothing
  // else, so a stroke retains its footprint instead of the painted layer.
  void handle_paint_stroke_history_event(CanvasWidget* canvas, const PaintStrokeHistoryEvent& event);
  // The whole document at a stored state: the snapshot itself, or the nearest
  // newer snapshot (or the live document) with the intervening stroke patches
  // written back (New Document From This State on a patch row).
  [[nodiscard]] Document materialize_history_state(const DocumentSession& target_session, bool in_undo_stack,
                                                   std::size_t index) const;
  struct PendingStrokePatch {
    std::int64_t session_id{0};
    std::int64_t snapshot_state_id{0};
    std::int64_t live_state_id{0};
    StrokePatch::Target target{StrokePatch::Target::LayerContent};
    LayerId layer_id{0};
    ChannelId channel_id{0};
  };
  std::optional<PendingStrokePatch> pending_stroke_patch_;
  // False keeps whole-document snapshots for paint strokes (PATCHY_STROKE_PATCH_HISTORY=0,
  // or the MainWindowTestAccess seam the comparison tests use).
  bool stroke_patch_history_enabled_{true};
  void update_undo_redo_actions();
  void show_whats_new();
  void show_about();

  QTabWidget* document_tabs_{nullptr};
  // Overlay child of document_tabs_, visible only while sessions_ is empty
  // (startup no longer auto-creates a document).
  StartPanel* start_panel_{nullptr};
  QPointer<QWidget> theme_effects_overlay_;  // a ThemeEffectsOverlay
  QMenu* theme_menu_{nullptr};
  QHash<QString, QAction*> theme_command_actions_;
  QTimer* theme_idle_timer_{nullptr};
  QPointer<QWidget> theme_splash_;
  // The one-time tool-settings load waits for the first canvas: load_tool_settings
  // needs a canvas to apply to and startup opens with none. While it is pending,
  // save_tool_settings writes nothing: a save before the load would overwrite the
  // stored values with the defaults donor's.
  bool startup_tool_settings_pending_{true};
  // Checks the palette button of the tool stored under tools/activeTool before any
  // document exists (the start panel shows the right tool); the first canvas then
  // activates it for real through load_tool_settings (GitHub issue 254).
  void restore_startup_tool_selection();
  void update_start_panel_visibility();
  // The Home Screen's minimum size on the tab area while it shows (StartPanel::minimumSizeHint),
  // the tab area's own minimum otherwise.
  void apply_home_screen_minimum_size();
  std::optional<QSize> document_tabs_minimum_before_home_;
  // Re-reads the options-bar controls create_actions initialized from the startup
  // defaults donor; runs after the deferred load_tool_settings.
  void sync_tool_option_controls_from_canvas();
  // The retouch tools' Sample controls (GitHub issue 382) from the active canvas.
  void sync_retouch_sample_controls_from_canvas();
  // Clone source settings (GitHub issue 424, docs/healing.md "Clone source settings"):
  // the gear popup's panel follows the active canvas.
  void refresh_clone_source_panel();
  // Window > Brush Dynamics and Effects: closes the floating Brush Dynamics and Effects window
  // (the Dynamics popup's panel; GitHub issue 506) when it is open, whatever the tool (GitHub
  // issue 869); otherwise picks the Brush tool from any other tool and opens it.
  void toggle_brush_settings_window();
  // Window > Brush Tips: the same for the floating tip chooser, picking the Brush tool first
  // when the active tool takes no tip.
  void toggle_brush_tips_window();
  // Both entries' check mark (the window is showing) and enabled state: opening needs a
  // document and no edit lock, closing an open window needs neither.
  void refresh_brush_window_actions();
  // Which brush windows the active tool can use; called from refresh_options_bar.
  void refresh_brush_tool_windows(bool edit_allowed);
  // Reopens the brush windows that were open when Patchy last quit (first show only).
  void restore_brush_tool_windows();
  // Applies the shared overlay settings to every canvas and both checkboxes, and saves them.
  void apply_clone_overlay_settings(bool shown, int opacity);
  // The Brush overlay (GitHub issue 517): applies to every canvas, saves, and syncs the gear.
  void apply_brush_overlay_settings(bool shown, int opacity);
  // Show Outline in the same gear (GitHub issue 517 follow-up): every canvas, saved.
  void apply_brush_outline_shown(bool shown);
  // Shows the overlay entries in the Smoothing gear for the Brush only, with current values.
  void sync_brush_overlay_menu();
  // The Sample choice for the document info lines ("active layer", ...).
  [[nodiscard]] QString retouch_sample_info_text() const;
  // The Crop bar's Preset list (GitHub issue 696; ui/crop_presets.hpp): fills the combo
  // (again after a language change or a saved preset coming or going), shows the row the
  // bar's style, ratio fields and pending box match without firing its handler, and applies
  // a picked row (a free mode, a ratio, a pixel size, Save Preset or Delete Preset).
  void rebuild_crop_preset_combo();
  void sync_crop_preset_combo();
  void apply_crop_preset_row(int combo_index);
  // Sets the crop style and the ratio fields in one step, so the canvas sees one change.
  void set_crop_style_and_ratio(int style, double ratio_width, double ratio_height);
  // O, Shift+O, H and P while a changed crop box is pending (GitHub issues 698 and 699):
  // next overlay, turn overlay, Show Cropped Area, Move Image Under Crop Box. From the
  // application event filter, like the digits.
  bool handle_crop_option_key_event(QObject* watched, QEvent* event);
  // Whether a built-in crop key is still on the command Patchy ships it on (or on nothing):
  // a key the user or the shortcut set gave to another command runs that command.
  [[nodiscard]] bool crop_option_key_available(const QKeySequence& key) const;
  // Names the O key in the Overlay list's tooltip while it applies; with `menu_opening`,
  // also shows the four keys in the Crop options menu's shortcut column.
  void refresh_crop_key_hints(bool menu_opening = false);
  // The ratio the canvas should constrain with under the current crop style.
  [[nodiscard]] double effective_crop_ratio_width() const noexcept;
  [[nodiscard]] double effective_crop_ratio_height() const noexcept;
  // Size style with its link button down: handle drags keep the box's proportion.
  [[nodiscard]] bool crop_size_link_active() const noexcept;
  // Stores the Crop options popup's values, hands them to every canvas, syncs
  // the popup's controls and saves them.
  void apply_crop_overlay_options(const CropOverlayOptions& options);
  void sync_crop_overlay_controls();
  void choose_crop_shield_color();
  // The Selection Brush's selection tint (docs/selection-brush.md): stored, shown on its
  // options-bar swatch and pushed to every canvas.
  void apply_selection_brush_overlay(QColor color, int opacity_percent);
  void choose_selection_brush_overlay_color();
  // The Selection Brush's fields and swatch from the active canvas.
  void sync_selection_brush_controls();
  // Pushes the overlay mirrors to the active canvas and syncs the overlay
  // controls (Turn Overlay only for Triangle and Golden Spiral).
  void apply_crop_guide_options();
  void sync_crop_guide_buttons_enabled(bool edit_allowed);
  // A Size-mode field committed `value` px for one axis; the linked axis follows
  // the box's current proportion when the link button is down.
  void handle_crop_size_value_changed(bool horizontal, int value);
  [[nodiscard]] bool crop_option_widget_visible(QWidget* widget) const;
  // The marquee's Fixed Ratio pair shows only for Fixed Ratio, the pixel pair otherwise.
  [[nodiscard]] bool marquee_option_widget_visible(QWidget* widget) const;
  // What CanvasWidget::set_marquee_fixed_size takes for the current style: the pixel
  // size, or for Fixed Ratio the ratio scaled to integers (the canvas reads only W / H).
  [[nodiscard]] QSize marquee_fixed_size_for_canvas() const;
  // Hands the Options bar every tool's row so it can keep one height across tool
  // switches (GitHub issue 91).
  void refresh_options_bar_rows(bool live_shape);
  // The open sessions, in creation order (ui/document_session_store.hpp owns the
  // list and the lookups; session_for_canvas / session_with_id forward to it).
  DocumentSessionStore sessions_;
  std::int64_t next_session_id_{1};
  // The ACTIVE document's canvas, the single source of truth for "current document"
  // (session()/document() resolve through it). Writers: activate_document_canvas (every
  // activation source, including new sessions, funnels through it);
  // never derive the active document from document_tabs_'s current tab, which is wrong
  // once a document floats in its own window.
  CanvasWidget* canvas_{nullptr};
  std::unordered_map<LayerId, LayerThumbnailCacheEntry> layer_thumbnail_cache_;
  // The other sessions' layer thumbnail caches, by session id (park_layer_thumbnail_cache).
  std::unordered_map<std::int64_t, std::unordered_map<LayerId, LayerThumbnailCacheEntry>>
      parked_layer_thumbnail_caches_;
  // Canvas extent the layer rows' thumbnails were last stamped for. A resize
  // reshapes every tile without moving any layer revision, so the per-widget
  // revision stamps alone would leave the old shapes on screen.
  QSize layer_thumbnail_extent_;
  struct ChannelThumbnailCacheEntry {
    std::uint64_t content_revision{0};
    QPixmap thumbnail;
  };
  std::unordered_map<ChannelId, ChannelThumbnailCacheEntry> channel_thumbnail_cache_;
  // Derived-row thumbnails: Composite, Red, Green, Blue, Cyan, Magenta, Yellow, Black,
  // keyed on the composite's cacheKey (docs/channels.md, "UI and performance").
  struct DerivedChannelThumbnails {
    const CanvasWidget* canvas{nullptr};
    qint64 source_key{0};
    std::shared_ptr<const CmykWorkingSpace> space;
    std::array<QPixmap, 8> thumbnails;
  };
  DerivedChannelThumbnails derived_channel_thumbnails_;
  QTimer* derived_channel_thumbnail_timer_{nullptr};
  int derived_channel_thumbnail_attempts_{0};
  // Saved/work path thumbnails, keyed on DocumentPath::content_revision (the
  // documented cache key) plus the canvas extent; refresh_paths_panel now
  // rides layer activation and every shape drag, so rows must not
  // re-rasterize unless their path (or the document size) changed.
  struct PathThumbnailCacheEntry {
    std::uint64_t content_revision{0};
    std::int32_t document_width{0};
    std::int32_t document_height{0};
    QPixmap thumbnail;
  };
  std::unordered_map<patchy::DocumentPathId, PathThumbnailCacheEntry> path_thumbnail_cache_;
  // The transient layer-path row's thumbnail, keyed on the layer's RENDER
  // revision (bumps on any layer change including pure moves - the outline
  // draws in document space, and translation no longer bumps the content
  // revision; over-invalidation is fine, the cache exists so layer-activation
  // refreshes stay cheap).
  struct LayerPathThumbnailCacheEntry {
    LayerId layer{0};
    std::uint64_t render_revision{0};
    std::int32_t document_width{0};
    std::int32_t document_height{0};
    QPixmap thumbnail;
  };
  LayerPathThumbnailCacheEntry layer_path_thumbnail_cache_;
  CanvasWidget* quick_mask_thumbnail_canvas_{nullptr};
  std::uint64_t quick_mask_thumbnail_revision_{0};
  QPixmap quick_mask_thumbnail_;
  bool swallow_next_canvas_left_press_{false};
  QPointer<QTextEdit> text_entry_selection_editor_;
  // A corner rotate drag on a box session (handle_text_box_rotate_event).
  struct TextBoxRotateDrag {
    QPointer<QTextEdit> editor;
    QTransform start_transform;
    QPointF center;  // document
    double start_pointer_degrees{0.0};
    double start_box_degrees{0.0};
    bool turned{false};  // the session was readied for a transform (the first move that turns)
  };
  std::optional<TextBoxRotateDrag> text_box_rotate_drag_;
  int text_entry_selection_anchor_{0};
  QListWidget* layer_list_{nullptr};
  QPointer<QWidget> layer_drop_hint_;
  QLineEdit* layer_name_filter_edit_{nullptr};
  QToolButton* layer_filter_button_{nullptr};
  QToolButton* layer_filter_clear_button_{nullptr};
  QMenu* layer_filter_menu_{nullptr};
  // Set while reveal/select rebuild for a new active layer (Selected only lists it).
  std::optional<LayerId> layer_filter_pending_active_;
  ChannelPanel* channel_panel_{nullptr};
  PathsPanel* paths_panel_{nullptr};
  std::optional<patchy::DocumentPathId> active_document_path_id_;
  // True while Stroke Path replays synthetic brush input: the per-stroke undo
  // pushes from the canvas's before-edit callback are suppressed so the whole
  // command stays one "Stroke path" history entry.
  bool scripted_stroke_undo_suppressed_{false};
  // The layer whose transient Paths-panel row the user explicitly dismissed
  // (empty-space click / Esc): auto-targeting skips it while that layer stays
  // active, so the outline stays hidden until the layer changes or the user
  // re-selects the row (Photoshop's target-path dismissal behavior).
  std::optional<LayerId> path_row_hidden_for_layer_;
  // The active layer at the last Paths-panel refresh: a change of layer to
  // one with its own path drops a stale work/saved-path target. Recorded
  // (not cleared) on the first refresh after a document switch.
  bool paths_panel_layer_recorded_{false};
  std::optional<LayerId> paths_panel_last_active_layer_;
  QAction* path_new_action_{nullptr};
  QAction* path_simplify_action_{nullptr};
  QAction* layer_shape_appearance_action_{nullptr};
  QAction* layer_copy_shape_attributes_action_{nullptr};
  QAction* layer_paste_shape_attributes_action_{nullptr};
  // Edit-menu actions the canvas right-click menu's shape section reuses.
  QAction* free_transform_action_{nullptr};
  QAction* transform_selection_action_{nullptr};
  // Edit > Transform's type entries (Scale to Perspective) and Warp, for the session menu.
  QList<QAction*> transform_mode_actions_;
  QAction* warp_transform_action_{nullptr};
  QAction* reset_rotation_skew_action_{nullptr};
  // Copies of Edit > Transform and Layer > Rotate & Flip holding the same QActions, for the
  // canvas right-click menu's layer and shape sections (GitHub #842). Never in the menu bar,
  // so a popup never borrows a native menu bar submenu.
  QMenu* canvas_transform_menu_{nullptr};
  QMenu* canvas_rotate_flip_menu_{nullptr};
  // The canvas menu's layer commands (desk card local-101): Layer > Duplicate Layer, and a
  // copy of Layer > Smart Objects without Convert to Smart Object, shown for a smart object.
  QAction* duplicate_layer_action_{nullptr};
  QMenu* canvas_smart_objects_menu_{nullptr};
  // Context-menu-only commands (no hotkey ids, never in the menu bar).
  QAction* transform_context_apply_action_{nullptr};
  QAction* transform_context_cancel_action_{nullptr};
  QList<QAction*> transform_context_turn_actions_;
  QAction* crop_context_apply_action_{nullptr};
  QAction* crop_context_cancel_action_{nullptr};
  // Rebuilt from the Ratio preset list on every crop menu.
  QList<QAction*> crop_context_ratio_actions_;
  QActionGroup* crop_context_ratio_group_{nullptr};
  QAction* define_custom_shape_action_{nullptr};
  // Unite / Subtract Front / Intersect / Exclude, enabled with a combinable
  // multi-selection (refresh_combine_shapes_action_states).
  std::array<QAction*, 4> layer_combine_actions_{};
  // Break Path at Point, Join End Points, Merge into One Point, Delete Segment (PathPointCommand
  // order), then the component commands (GitHub #555).
  std::array<QAction*, 4> path_point_actions_{};
  QAction* path_shapes_color_action_{nullptr};
  QAction* path_merge_shapes_action_{nullptr};
  QPushButton* path_merge_shapes_button_{nullptr};  // the options bar's Merge Shapes
  QAction* path_split_shapes_action_{nullptr};
  QPushButton* path_split_shapes_button_{nullptr};  // the options bar's Split Shapes
  QAction* path_shapes_to_new_layer_action_{nullptr};
  QAction* path_shapes_copy_to_new_layer_action_{nullptr};
  QAction* path_shapes_cut_action_{nullptr};
  QAction* path_shapes_copy_action_{nullptr};
  QAction* path_shapes_paste_action_{nullptr};
  // Layer > Arrange > Align (AlignEdge order) and Distribute (DistributeMode
  // order); the Move tool's options-bar buttons wrap these same QActions.
  std::array<QAction*, 6> layer_align_actions_{};
  std::array<QAction*, 8> layer_distribute_actions_{};
  // Prevent Auto-Nesting, checked when every selected layer has the lock
  // (refresh_layer_controls); shared with the layer context menu's Lock submenu.
  QAction* layer_prevent_auto_nesting_action_{nullptr};
  // Layer > Arrange > Link Layers (reads Unlink Layers for one link group) and Select Linked
  // Layers (GitHub issue 656); also in the layer context menu. layer_unlink_action_ is the
  // layer.unlink key, on the window only. refresh_layer_link_action_states owns their states.
  QAction* layer_link_action_{nullptr};
  QAction* layer_unlink_action_{nullptr};
  QAction* layer_select_linked_action_{nullptr};
  QPushButton* layer_link_button_{nullptr};
  // Lock Transparent Pixels (GitHub issue 529): "/" by default; on the window and in the layer
  // context menu's Lock submenu.
  QAction* layer_lock_transparent_pixels_action_{nullptr};
  // Layer > Hide & Lock's other locks and Layer > Layer Style's pages and effects switch
  // (GitHub issue 627; refresh_layer_menu_lock_and_style_states).
  QAction* layer_menu_lock_image_pixels_action_{nullptr};
  QAction* layer_menu_lock_position_action_{nullptr};
  QAction* layer_menu_lock_all_action_{nullptr};
  QAction* layer_menu_show_layer_styles_action_{nullptr};
  // Layer > Rasterize (GitHub issue 627 follow-up; populate_layer_rasterize_menu).
  QMenu* layer_menu_rasterize_menu_{nullptr};
  std::vector<QAction*> layer_menu_style_page_actions_;
  QAction* layer_toggle_visibility_action_{nullptr};
  // Layer > Merge > Merge Visible (refresh_merge_visible_action_state).
  QAction* layer_merge_visible_layers_action_{nullptr};
  // Merge Selected to New Layer (Copy): the layer context menu's Merge submenu and the window.
  QAction* layer_merge_selected_to_new_action_{nullptr};
  QAction* layer_align_to_selection_action_{nullptr};
  QAction* layer_align_to_canvas_action_{nullptr};
  // Align To: Canvas (true) or Selection (false). Not persisted: every launch
  // starts at Selection (Seth, September 2026).
  bool align_to_canvas_{false};
  QAction* path_fill_action_{nullptr};
  QAction* path_stroke_action_{nullptr};
  QAction* path_make_selection_action_{nullptr};
  QAction* path_from_selection_action_{nullptr};
  QAction* path_duplicate_action_{nullptr};
  QAction* path_clipping_action_{nullptr};
  QAction* path_delete_action_{nullptr};
  OpacitySpinBox* opacity_spin_{nullptr};
  QSpinBox* fill_opacity_spin_{nullptr};
  QTimer* layer_opacity_apply_timer_{nullptr};
  QTimer* layer_opacity_idle_timer_{nullptr};
  QTimer* layer_opacity_digit_finish_timer_{nullptr};
  QTimer* layer_fill_opacity_apply_timer_{nullptr};
  QTimer* layer_fill_opacity_idle_timer_{nullptr};
  QTimer* layer_blend_idle_timer_{nullptr};
  QTimer* layer_blend_preview_timer_{nullptr};
  QTimer* tool_settings_save_timer_{nullptr};
  QComboBox* blend_combo_{nullptr};
  QCheckBox* visible_check_{nullptr};
  QToolButton* lock_transparent_pixels_button_{nullptr};
  QToolButton* lock_image_pixels_button_{nullptr};
  QToolButton* lock_position_button_{nullptr};
  QToolButton* lock_all_button_{nullptr};
  QPushButton* add_layer_mask_button_{nullptr};
  QToolButton* layer_styles_button_{nullptr};
  QMenu* layer_color_menu_{nullptr};
  std::array<QAction*, kLayerColorLast + 1U> layer_color_actions_{};
  QAction* selection_new_mode_action_{nullptr};
  QAction* selection_add_mode_action_{nullptr};
  QAction* selection_subtract_mode_action_{nullptr};
  QAction* selection_intersect_mode_action_{nullptr};
  QAction* quick_mask_action_{nullptr};
  // Edit > Remove Object, shared with the Patch options-bar button and the
  // canvas context menu, whose selection section is this list (nullptr =
  // separator; the actions are the menus' own).
  QAction* remove_object_action_{nullptr};
  QList<QAction*> selection_context_actions_;
  // View > Seamless Tiling > Seamless Tiling in Window: per-canvas state, so the check syncs on tab switch.
  QAction* tiling_mode_action_{nullptr};
  // The color well's swatches, inside tool_palette_footer_ (tool_palette_footer.hpp).
  ColorWellSwatch* primary_color_button_{nullptr};
  ColorWellSwatch* secondary_color_button_{nullptr};
  ToolPaletteFooter* tool_palette_footer_{nullptr};
  // Customize Tool Palette: the palette's items (tool_palette_layout.hpp), the current
  // choice, the dialog's action, and the Layers footer buttons by permanent id.
  ToolPaletteLayout* tool_palette_layout_{nullptr};
  ToolPaletteCustomization tool_palette_customization_;
  // When tool groups open (Preferences, app_settings.hpp); the flyout buttons' openers follow it.
  ToolFlyoutOpenMode tool_flyout_open_mode_{ToolFlyoutOpenMode::Hold};
  // Whether a group's plain letter only selects the tool its button shows, never walking the
  // group (Preferences, app_settings.hpp).
  bool use_shift_for_tool_switch_{true};
  QAction* customize_tool_palette_action_{nullptr};
  ToolPalettePosition tool_palette_position_{ToolPalettePosition::Left};
  // Window > Tool Palette Layout (Customize Tool Palette..., then the three spots) and the three
  // position entries, indexed by ToolPalettePosition.
  QMenu* tool_palette_position_menu_{nullptr};
  std::array<QAction*, 3> tool_palette_position_actions_{};
  struct LayerFooterButton {
    const char* id;
    QAbstractButton* button;
    const char* name_source;
  };
  std::vector<LayerFooterButton> layer_footer_buttons_;
  // The footer's wrapping row; apply_layer_footer_visibility re-adds the buttons in order.
  QLayout* layer_footer_layout_{nullptr};
  ToolbarIconSize layer_footer_icon_size_{ToolbarIconSize::Normal};
  // The footer buttons in the customization's order (resolved_layer_footer_order).
  [[nodiscard]] std::vector<const LayerFooterButton*> ordered_layer_footer_buttons() const;
  // Layer > Arrange > Bring to Front / Send to Back (GitHub issue 468); the footer's Shift-click
  // Move Up / Move Down run them too.
  QAction* layer_bring_to_front_action_{nullptr};
  QAction* layer_send_to_back_action_{nullptr};
  // The toolbar icon size's factor (Preferences; app_settings.hpp), 1 at Normal.
  double tool_palette_factor_{1.0};
  QDialog* color_dialog_{nullptr};
  QAction* window_foreground_color_action_{nullptr};
  QCheckBox* move_auto_select_check_{nullptr};
  QComboBox* move_auto_select_target_combo_{nullptr};
  QCheckBox* move_show_transform_controls_check_{nullptr};
  // Mirrors View > Snap (view_snap_action_) on the Move tool's options bar.
  QCheckBox* move_snap_check_{nullptr};
  QToolButton* move_align_more_button_{nullptr};
  QComboBox* transform_reference_combo_{nullptr};
  // Unit-entry fields: X/Y native px, W/H native percent (of the original extent),
  // Angle native degrees; each accepts any typed unit token (Photoshop behavior).
  UnitSpinBox* transform_x_spin_{nullptr};
  UnitSpinBox* transform_y_spin_{nullptr};
  UnitSpinBox* transform_scale_x_spin_{nullptr};
  UnitSpinBox* transform_scale_y_spin_{nullptr};
  QPushButton* transform_link_scale_button_{nullptr};
  UnitSpinBox* transform_rotation_spin_{nullptr};
  QComboBox* transform_interpolation_combo_{nullptr};
  // Shared session trio: warp-mode toggle + apply + cancel, shown for BOTH the
  // free-transform and warp sessions (Photoshop's options-bar layout).
  QPushButton* transform_warp_mode_button_{nullptr};
  // The session bar's Skew, Distort and Perspective buttons (GitHub issue 299);
  // Warp is transform_warp_mode_button_.
  std::vector<QPushButton*> transform_type_buttons_;
  QPushButton* transform_apply_button_{nullptr};
  QPushButton* transform_cancel_button_{nullptr};
  QComboBox* warp_style_combo_{nullptr};
  QDoubleSpinBox* warp_bend_spin_{nullptr};
  QSlider* warp_bend_slider_{nullptr};  // repeats warp_bend_spin_ (GitHub issue 719 follow-up)
  // Crop tool options: the Preset list (the free modes Ratio and Size, the ratio and
  // pixel-size presets, saved presets, Save / Delete), then the fields of the current
  // style (Ratio: the ratio pair with its swap button and Clear; Size: unit Width/Height
  // fields that mirror and resize the box, a swap button between them and the link button
  // after), and the session apply/reset pair (enabled only while the box differs from the
  // canvas frame). The two field sets swap visibility through crop_option_widget_visible.
  QComboBox* crop_preset_combo_{nullptr};
  QDoubleSpinBox* crop_ratio_w_spin_{nullptr};
  QDoubleSpinBox* crop_ratio_h_spin_{nullptr};
  QAbstractButton* crop_ratio_swap_button_{nullptr};
  QPushButton* crop_ratio_clear_button_{nullptr};
  UnitIntSpinBox* crop_width_spin_{nullptr};
  UnitIntSpinBox* crop_height_spin_{nullptr};
  QAbstractButton* crop_size_swap_button_{nullptr};
  QPushButton* crop_link_size_button_{nullptr};
  std::vector<QWidget*> crop_ratio_option_widgets_;
  std::vector<QWidget*> crop_size_option_widgets_;
  QPushButton* crop_apply_button_{nullptr};
  // Straighten (GitHub issue 702): checked while the canvas's Straighten line is armed.
  QPushButton* crop_straighten_button_{nullptr};
  // Canvas Size's two layer options on the Crop bar. "Delete Cropped Pixels"
  // (Photoshop's option and default: on) crops every layer to the new canvas;
  // off, layers keep their off-canvas pixels like Canvas Size. "Delete
  // Off-Canvas Layers" (off) drops layers left fully outside the box.
  QCheckBox* crop_delete_pixels_check_{nullptr};
  QCheckBox* crop_delete_layers_check_{nullptr};
  // The Crop options popup (GitHub issue 326): Show Cropped Area and the crop
  // shield's on/off, color and opacity (current_crop_overlay_options_).
  QToolButton* crop_options_button_{nullptr};
  QAction* crop_show_cropped_area_action_{nullptr};
  QAction* crop_shield_action_{nullptr};
  // Move Image Under Crop Box (GitHub issue 699; tools/cropMoveImageUnderBox, off by
  // default): the popup's checkable entry, last in the menu. The command
  // crop.move_image_under_box is a second action that toggles it, so the entry's text
  // can carry the P key hint.
  QAction* crop_move_image_action_{nullptr};
  QPushButton* crop_shield_color_button_{nullptr};
  QPushButton* selection_brush_overlay_color_button_{nullptr};
  QSpinBox* selection_brush_overlay_opacity_spin_{nullptr};
  QSpinBox* crop_shield_opacity_spin_{nullptr};
  // Crop composition overlay (GitHub issue 325): the guide combo (items in
  // CanvasWidget::CropOverlay order, data = the tools/cropOverlay token), and at
  // the top of the Crop options menu Turn Overlay (Triangle and Golden Spiral)
  // and the Always / While Dragging choice. Next Overlay (GitHub issue 698) leads the
  // menu; it and Turn Overlay and Show Cropped Area show their crop keys there.
  QComboBox* crop_overlay_combo_{nullptr};
  QAction* crop_overlay_next_action_{nullptr};
  QAction* crop_overlay_turn_action_{nullptr};
  QAction* crop_overlay_show_always_action_{nullptr};
  QAction* crop_overlay_show_while_dragging_action_{nullptr};
  QPushButton* patch_remove_object_button_{nullptr};
  QSpinBox* red_eye_pupil_spin_{nullptr};
  QSlider* red_eye_pupil_slider_{nullptr};
  QSpinBox* red_eye_darken_spin_{nullptr};
  QSlider* red_eye_darken_slider_{nullptr};
  QComboBox* color_replace_mode_combo_{nullptr};
  QComboBox* color_replace_sampling_combo_{nullptr};
  QComboBox* color_replace_limits_combo_{nullptr};
  QSpinBox* color_replace_tolerance_spin_{nullptr};
  QCheckBox* color_replace_anti_alias_check_{nullptr};
  QComboBox* background_eraser_sampling_combo_{nullptr};
  QComboBox* background_eraser_limits_combo_{nullptr};
  QSpinBox* background_eraser_tolerance_spin_{nullptr};
  QCheckBox* background_eraser_protect_foreground_check_{nullptr};
  QSpinBox* magic_eraser_tolerance_spin_{nullptr};
  QCheckBox* magic_eraser_anti_alias_check_{nullptr};
  QCheckBox* magic_eraser_contiguous_check_{nullptr};
  QCheckBox* magic_eraser_sample_all_layers_check_{nullptr};
  QSpinBox* magic_eraser_opacity_spin_{nullptr};
  QSlider* magic_eraser_opacity_slider_{nullptr};
  QCheckBox* object_select_sample_all_layers_check_{nullptr};
  QComboBox* object_select_model_combo_{nullptr};
  QPushButton* select_subject_button_{nullptr};
  QPushButton* remove_background_button_{nullptr};
  QAction* select_subject_action_{nullptr};
  QAction* select_background_action_{nullptr};
  QAction* select_object_action_{nullptr};
  QAction* remove_background_action_{nullptr};
  // Shown in the canvas right-click menu while a selection tool is active and the click is
  // not inside a selection (CanvasWidget::set_selection_tool_context_actions_callback).
  QList<QAction*> selection_tool_context_actions_;
  // The canvas right-click menu's section while the Zoom tool is active: the View menu's
  // zoom actions (CanvasWidget::set_zoom_tool_context_actions_callback, GitHub issue 300).
  QList<QAction*> zoom_tool_context_actions_;
  // Frees the subject model a while after the last Select Subject (it reloads on use).
  QTimer* subject_model_release_timer_{nullptr};
  QPushButton* crop_cancel_button_{nullptr};
  // Perspective Crop bar (GitHub issue 328): W, H and Resolution (0 shows blank: from
  // the corners, or the document's resolution), Front Image, Clear, Show Grid, Apply/X.
  UnitIntSpinBox* perspective_crop_width_spin_{nullptr};
  UnitIntSpinBox* perspective_crop_height_spin_{nullptr};
  QDoubleSpinBox* perspective_crop_resolution_spin_{nullptr};
  QCheckBox* perspective_crop_grid_check_{nullptr};
  QToolButton* perspective_crop_turn_button_{nullptr};
  QPushButton* perspective_crop_apply_button_{nullptr};
  QPushButton* perspective_crop_cancel_button_{nullptr};
  // Ruler bar (GitHub issue 331): X, Y, W, H, A, L1, L2 values, then the buttons.
  std::array<QLabel*, 7> ruler_readout_labels_{};
  QPushButton* ruler_straighten_layer_button_{nullptr};
  QPushButton* ruler_straighten_image_button_{nullptr};
  QPushButton* ruler_clear_button_{nullptr};
  QCheckBox* clone_aligned_check_{nullptr};
  QToolButton* clone_source_options_button_{nullptr};
  QMenu* clone_source_menu_{nullptr};
  CloneSourcePanel* clone_source_panel_{nullptr};
  QAction* window_brush_settings_action_{nullptr};
  QAction* window_brush_tips_action_{nullptr};
  bool brush_tool_windows_restored_{false};
  // The overlay settings every canvas shares (tools/cloneOverlay, tools/cloneOverlayOpacity).
  bool current_clone_overlay_shown_{true};
  int current_clone_overlay_opacity_{100};
  QComboBox* retouch_sample_layers_combo_{nullptr};
  QComboBox* healing_mode_combo_{nullptr};
  QCheckBox* retouch_ignore_adjustments_check_{nullptr};
  QCheckBox* mixer_sample_all_layers_check_{nullptr};
  QComboBox* patch_mode_combo_{nullptr};
  QComboBox* content_aware_move_mode_combo_{nullptr};
  QComboBox* content_aware_move_destination_combo_{nullptr};
  // Null in builds without automatic selection (the option is left out there).
  QCheckBox* content_aware_move_object_selection_check_{nullptr};
  QComboBox* mixer_combination_combo_{nullptr};
  // The Smoothing gear button and its four checkable menu actions.
  QToolButton* brush_smoothing_options_button_{nullptr};
  QAction* brush_smoothing_pulled_string_action_{nullptr};
  QAction* brush_smoothing_catch_up_action_{nullptr};
  QAction* brush_smoothing_catch_up_end_action_{nullptr};
  QAction* brush_smoothing_zoom_adjust_action_{nullptr};
  // The Brush overlay entries in the same gear (GitHub issue 517), shown for the Brush only.
  QAction* brush_overlay_separator_{nullptr};
  QAction* brush_overlay_action_{nullptr};
  QAction* brush_outline_action_{nullptr};
  QAction* brush_overlay_opacity_action_{nullptr};
  QSpinBox* brush_overlay_opacity_spin_{nullptr};
  QWidget* brush_overlay_opacity_row_{nullptr};  // its label lines up with the item text
  QLabel* brush_overlay_opacity_label_{nullptr};
  QCheckBox* patch_transparent_check_{nullptr};
  QComboBox* pattern_stamp_pattern_combo_{nullptr};
  QCheckBox* pattern_stamp_aligned_check_{nullptr};
  QSpinBox* local_adjustment_strength_spin_{nullptr};
  QSpinBox* smudge_strength_spin_{nullptr};
  QComboBox* local_tone_range_combo_{nullptr};
  QCheckBox* local_protect_tones_check_{nullptr};
  QComboBox* sponge_mode_combo_{nullptr};
  QComboBox* brush_mode_combo_{nullptr};
  QComboBox* eyedropper_sample_size_combo_{nullptr};
  QComboBox* wand_sample_size_combo_{nullptr};  // the Magic Wand's own Sample (GitHub issue 435)
  QComboBox* eyedropper_sample_layers_combo_{nullptr};
  QPushButton* eyedropper_sets_foreground_button_{nullptr};
  QPushButton* eyedropper_sets_background_button_{nullptr};
  QCheckBox* eyedropper_show_sample_ring_check_{nullptr};
  QCheckBox* eyedropper_picks_opacity_check_{nullptr};
  QCheckBox* sponge_vibrance_check_{nullptr};
  QCheckBox* wand_contiguous_check_{nullptr};
  QCheckBox* fill_contiguous_check_{nullptr};
  QCheckBox* zoom_scrubby_check_{nullptr};
  QAction* zoom_in_mode_action_{nullptr};
  QAction* zoom_out_mode_action_{nullptr};
  QPushButton* zoom_actual_pixels_button_{nullptr};
  QPushButton* zoom_fit_screen_button_{nullptr};
  QPushButton* zoom_fill_screen_button_{nullptr};
  // Rotate View tool options (docs/view-navigation-rotation.md).
  UnitSpinBox* rotate_view_angle_spin_{nullptr};
  QPushButton* rotate_view_reset_button_{nullptr};
  bool syncing_rotate_view_angle_{false};
  void sync_rotate_view_angle_spin();
  // View > Rotate View > Flip Horizontal's and Flip Vertical's check marks follow the current canvas.
  void sync_view_flip_action();
  QCheckBox* wand_sample_all_layers_check_{nullptr};
  QCheckBox* quick_select_sample_all_layers_check_{nullptr};
  QCheckBox* quick_select_enhance_edge_check_{nullptr};
  QComboBox* brush_preset_combo_{nullptr};
  BrushTipLibrary* brush_tip_library_{nullptr};
  BrushAutomationLibrary* brush_automation_library_{nullptr};
  std::shared_ptr<const BrushTip> active_preset_tip_;
  QString active_automation_preset_id_;
  std::optional<ScriptStroke> active_automation_brush_;
  PatternLibrary* pattern_library_{nullptr};
  // Workers that read, decode and seed preset libraries while the window is built;
  // the getters adopt their results (docs/startup-performance.md).
  std::shared_ptr<StartupLibraryPreloads> library_preloads_;
  void start_library_preloads();
  void adopt_preloaded_pattern_library();
  // A document whose layers name a pattern it does not hold takes the tile from the pattern
  // library, or from the bundled presets, as the Layer Style pickers already present it
  // (GitHub issue 755, docs/style-presets-patterns.md). Not an edit: no history step, and the
  // document is not marked modified. The library is asked for only when a tile is missing.
  // True when a tile was taken; the caller refreshes the canvas.
  bool adopt_library_patterns(Document& target);
  // The same for every open document, refreshing each canvas that gained a tile. While a
  // preview dialog holds the edit lock it waits for the lock's release: such a dialog puts
  // the document's pattern store back when it closes.
  void adopt_library_patterns_in_open_documents();
  bool library_patterns_adoption_pending_{false};
  // Test seam: while held, the pattern preload worker of every window constructed afterwards
  // keeps its result back until that window asks for the library (pattern_library()), the
  // window is destroyed, or the hold is released, so a test can drive a window whose
  // preload has not landed yet (docs/startup-performance.md).
  static void hold_pattern_preload_for_tests(bool hold);
  GradientLibrary* gradient_library_{nullptr};
  CustomShapeLibrary* custom_shape_library_{nullptr};
  StyleLibrary* style_library_{nullptr};
  ContourLibrary* contour_library_{nullptr};
  BrushTipPicker* brush_tip_picker_{nullptr};
  // Created on first use, a child of this window (the stay-open Shape Appearance window).
  ShapeAppearancePanel* shape_appearance_panel_{nullptr};
  bool shape_appearance_panel_refresh_queued_{false};
  BrushDynamicsButton* brush_dynamics_button_{nullptr};
  QString active_brush_tip_id_;
  // Session-only dynamics for the procedural Round brush. Deliberately never persisted: every
  // launch starts with a plain Round brush, so a weird leftover setup cannot confuse anyone.
  patchy::BrushDynamics round_brush_dynamics_{};
  double round_brush_base_angle_degrees_{0.0};
  double round_brush_base_roundness_{100.0};
  // A sampled tip's angle turned by the keys and not yet written to the tip library: the
  // canvas shows it at once, the sidecar write waits for the keys to rest (a held key
  // repeats about thirty times a second).
  struct PendingBrushRotation {
    QString tip_id;
    double angle_degrees{0.0};
  };
  std::optional<PendingBrushRotation> pending_brush_rotation_;
  QTimer* brush_rotation_save_timer_{nullptr};
  QComboBox* gradient_method_combo_{nullptr};
  QComboBox* gradient_mode_combo_{nullptr};
  QSpinBox* gradient_opacity_spin_{nullptr};
  QSlider* gradient_opacity_slider_{nullptr};
  QCheckBox* gradient_reverse_check_{nullptr};
  QPushButton* gradient_preview_button_{nullptr};
  QPushButton* gradient_presets_button_{nullptr};
  // The gradient preset last applied from the presets popup or Previous/Next Preset
  // (session only); Next Preset steps on from it.
  QString gradient_preset_id_;
  QPushButton* gradient_edit_stops_button_{nullptr};
  QFontComboBox* text_font_combo_{nullptr};
  UnitSpinBox* text_size_spin_{nullptr};
  QComboBox* text_style_combo_{nullptr};
  // Off the bar since GitHub issue 673; the Character panel's list mirrors it.
  int text_anti_alias_{kTextAntiAliasSmooth};
  QComboBox* text_character_anti_alias_combo_{nullptr};
  QToolButton* text_color_button_{nullptr};
  QPushButton* text_faux_bold_button_{nullptr};
  QPushButton* text_faux_italic_button_{nullptr};
  QPushButton* text_underline_button_{nullptr};
  QButtonGroup* text_alignment_group_{nullptr};
  QPushButton* text_align_left_button_{nullptr};
  QPushButton* text_align_center_button_{nullptr};
  QPushButton* text_align_right_button_{nullptr};
  QPushButton* text_justify_button_{nullptr};
  QPushButton* text_orientation_button_{nullptr};
  QPushButton* text_rtl_button_{nullptr};
  // Layer id and revisions the bar toggles last read, so an unchanged layer costs nothing.
  QString text_options_toggles_sync_key_;
  // The size the options bar last set on its own (points). While the spin still shows it, a
  // new session re-derives the size from the document / dragged box; a size the user typed
  // sticks (last used, like Photoshop).
  double text_size_auto_points_{48.0};
  [[nodiscard]] int automatic_text_size_px(std::optional<int> box_height) const;
  // The Paragraph panel's Direction combo; null while the panel is closed.
  QComboBox* text_direction_combo_{nullptr};
  // Toggling Vertical with nothing to convert arms the NEXT new type layer once; a new session
  // always starts horizontal otherwise (never persisted: a sticky default surprised users).
  bool text_vertical_next_{false};
  // apply_text_character_edit runs one hidden session per selected text layer under a
  // single snapshot: the first commit that reaches a push site takes it, the later commits
  // are told to skip theirs.
  bool text_commit_snapshot_suppressed_{false};
  // Set only while resolve_missing_fonts runs its hidden sessions: add_text_at skips the
  // missing-font prompt and swaps exactly these families instead of substituting.
  std::optional<QHash<QString, QString>> text_font_replacements_;
  // The replacements answer for every font of the edit: whatever they leave out, or cannot draw, is
  // substituted as always. Resolve Missing Fonts leaves fonts it was not told about alone.
  bool text_font_replacements_cover_all_{false};
  bool text_edit_declined_{false};  // the last question was cancelled (a search stops on it)
  bool text_family_changed_{false};  // the font list applied a new family; its `activated` follows
  bool type_font_memory_paused_{false};  // the stress test types in a font of its own
  // Those hidden sessions rewrite the options-bar widgets from each layer they open (and
  // the commits refresh the bar); the widget slots must not start a nested layer edit from
  // those writes.
  bool applying_text_options_to_layers_{false};
  // While above zero, refresh_layer_list, refresh_layer_controls and refresh_options_bar only
  // note that they were asked for; the outermost end_deferred_panel_refreshes runs each one
  // once. Multi-layer hidden-session passes (Update All Text Layers, Resolve Missing Fonts,
  // the scripted text edits) use it: a rebuild per commit cost O(layers) each, and the
  // rebuilt rows a long event delivery cannot delete yet piled up (GitHub issue 686).
  int panel_refresh_deferral_depth_{0};
  bool deferred_layer_list_refresh_{false};
  bool deferred_layer_list_retire_rows_{false};
  bool deferred_layer_controls_refresh_{false};
  bool deferred_options_bar_refresh_{false};
  // How many Layers panel rebuilds ran; tests pin that a batch pass rebuilds once.
  std::uint64_t layer_list_rebuild_count_{0};
  // The eye gesture whose hidden-folder message is in the status bar (set_layer_visibility).
  std::uint64_t hidden_folder_hint_gesture_{0};
  // Set by activate_document_canvas around its rebuild on a return to a document whose rows
  // the panel has shown before: rows out of view wait (issue 853).
  bool defer_offscreen_layer_rows_{false};
  std::vector<DeferredLayerRow> deferred_layer_rows_;
  // layer_list_rebuild_count_ of the rebuild that left deferred_layer_rows_.
  std::uint64_t deferred_layer_rows_generation_{0};
  std::uint64_t layer_row_replace_count_{0};
  // Skips the layer-to-widgets sync when nothing it shows has changed (it runs from every
  // layer-controls refresh).
  QString text_options_layer_sync_key_;
  // Bumped per text-color change so only the last debounced layer apply runs.
  int text_layer_color_apply_generation_{0};
  QPushButton* text_warp_button_{nullptr};
  // Character panel (leading / tracking / glyph scales) for the live editor session;
  // the dialog and its controls are exempt from the focus-loss auto-commit via
  // is_text_option_widget, unlike Warp which commits first.
  QPushButton* text_character_button_{nullptr};
  QPointer<QDialog> text_character_dialog_;
  QPointer<FindReplaceTextDialog> find_replace_text_dialog_;
  // The session Find Next or Find Previous opened last, to tell it from one the user opened.
  QPointer<QTextEdit> find_opened_text_editor_;
  // What the Find and Replace Text window last showed (this run only).
  FindReplaceTextState find_replace_text_state_;
  QLabel* text_character_hint_label_{nullptr};
  QLabel* path_point_count_chip_{nullptr};
  QDoubleSpinBox* hdr_exposure_spin_{nullptr};
  QCheckBox* text_character_auto_leading_{nullptr};
  UnitSpinBox* text_character_leading_spin_{nullptr};
  QCheckBox* text_character_fit_lines_{nullptr};
  QSpinBox* text_character_word_gap_spin_{nullptr};
  QSpinBox* text_character_line_gap_spin_{nullptr};
  TextKerningSpinBox* text_character_kerning_spin_{nullptr};
  QPushButton* text_character_metrics_button_{nullptr};
  QSpinBox* text_character_tracking_spin_{nullptr};
  UnitSpinBox* text_character_baseline_shift_spin_{nullptr};
  QSpinBox* text_character_h_scale_spin_{nullptr};
  QSpinBox* text_character_v_scale_spin_{nullptr};
  // Checkable buttons at the head of the first style row (text_character_style_icon 8 and 9).
  QPushButton* text_character_faux_bold_{nullptr};
  QPushButton* text_character_faux_italic_{nullptr};
  // Vertical type only: rotate Roman glyphs along the column (Photoshop's Standard Vertical
  // Roman Alignment, /BaselineDirection 2).
  QCheckBox* text_character_rotate_roman_{nullptr};
  // Character panel style toggles (GitHub issue 346), in apply_text_character_style_to_active_editor
  // order.
  std::array<QPushButton*, 14> text_character_style_buttons_{};
  // Paragraph panel (alignment, indents, spacing), exempt from the focus-loss auto-commit
  // like the Character panel.
  QPushButton* text_paragraph_button_{nullptr};
  QPointer<QDialog> text_paragraph_dialog_;
  QLabel* text_paragraph_hint_label_{nullptr};
  QComboBox* text_paragraph_align_combo_{nullptr};
  // The panel's mirror of the options bar's Vertical toggle; text_direction_combo_ lives in the
  // panel too. Both are null while it is closed.
  QCheckBox* text_paragraph_vertical_check_{nullptr};
  UnitSpinBox* text_paragraph_first_line_indent_spin_{nullptr};
  UnitSpinBox* text_paragraph_start_indent_spin_{nullptr};
  UnitSpinBox* text_paragraph_end_indent_spin_{nullptr};
  UnitSpinBox* text_paragraph_space_before_spin_{nullptr};
  UnitSpinBox* text_paragraph_space_after_spin_{nullptr};
  QPushButton* text_paragraph_bullets_button_{nullptr};
  QPushButton* text_paragraph_numbers_button_{nullptr};
  QComboBox* text_paragraph_list_combo_{nullptr};
  QSpinBox* text_paragraph_list_level_spin_{nullptr};
  QSpinBox* text_paragraph_list_start_spin_{nullptr};
  QPushButton* text_paragraph_list_start_button_{nullptr};
  // Session apply/cancel for the inline text editor (Photoshop's options-bar
  // commit/cancel); visible only while an editor is open, managed by
  // refresh_options_bar(), never registered as per-tool option widgets.
  QPushButton* text_apply_button_{nullptr};
  QPushButton* text_cancel_button_{nullptr};
  QListWidget* history_list_{nullptr};
  QLabel* document_info_label_{nullptr};
  DocumentPathLabel* document_path_label_{nullptr};
  QLabel* active_layer_info_label_{nullptr};
  QLabel* active_layer_geometry_label_{nullptr};
  QLabel* active_layer_mask_label_{nullptr};
  QLabel* active_layer_adjustment_label_{nullptr};
  QLabel* active_layer_text_label_{nullptr};
  QLabel* active_layer_shape_label_{nullptr};
  QWidget* properties_shape_size_panel_{nullptr};
  // The Artboard tool's options and the Properties panel's artboard section.
  ArtboardPresetPicker* artboard_preset_picker_{nullptr};
  QSpinBox* artboard_width_spin_{nullptr};
  QSpinBox* artboard_height_spin_{nullptr};
  QComboBox* artboard_background_combo_{nullptr};
  bool artboard_auto_nest_{true};
  QWidget* properties_artboard_panel_{nullptr};
  QSpinBox* properties_artboard_x_spin_{nullptr};
  QSpinBox* properties_artboard_y_spin_{nullptr};
  QSpinBox* properties_artboard_width_spin_{nullptr};
  QSpinBox* properties_artboard_height_spin_{nullptr};
  QComboBox* properties_artboard_background_combo_{nullptr};
  // A run of arrow-key artboard nudges folds into one undo step while nothing else edits.
  struct ArtboardNudgeRun {
    std::int64_t session_id{0};
    LayerId artboard{0};
    std::int64_t revision{-1};
  };
  ArtboardNudgeRun artboard_nudge_run_{};
  // The same for the values one artboard X/Y/W/H field sends (Properties panel, options
  // bar) until its editingFinished: a label or field scrub, or a run of arrow steps, is
  // one undo step.
  ArtboardNudgeRun artboard_field_edit_run_{};
  enum class ArtboardFieldPreview { None, Properties, OptionsBar };
  ArtboardFieldPreview artboard_field_preview_{ArtboardFieldPreview::None};
  std::int64_t artboard_field_preview_session_{0};
  [[nodiscard]] bool continues_artboard_field_edit(LayerId id) const;
  UnitSpinBox* properties_shape_width_spin_{nullptr};
  UnitSpinBox* properties_shape_height_spin_{nullptr};
  UnitSpinBox* properties_shape_x_spin_{nullptr};
  UnitSpinBox* properties_shape_y_spin_{nullptr};
  // Live-shape rows (GitHub #521): Radius for rectangles, Sides and Star inset for polygons.
  QWidget* properties_live_shape_panel_{nullptr};
  QWidget* properties_shape_radius_row_{nullptr};
  QWidget* properties_polygon_row_{nullptr};
  UnitSpinBox* properties_shape_radius_spin_{nullptr};
  QSpinBox* properties_polygon_sides_spin_{nullptr};
  QSpinBox* properties_polygon_star_inset_spin_{nullptr};
  // A star's Inner radius and the Left / Right curve of its sides (GitHub #820).
  QWidget* properties_polygon_inner_radius_row_{nullptr};
  QWidget* properties_polygon_curve_row_{nullptr};
  UnitSpinBox* properties_polygon_inner_radius_spin_{nullptr};
  QSpinBox* properties_polygon_left_curve_spin_{nullptr};
  QSpinBox* properties_polygon_right_curve_spin_{nullptr};
  QPushButton* properties_shape_link_size_button_{nullptr};
  QWidget* properties_layer_size_panel_{nullptr};
  UnitSpinBox* properties_layer_width_spin_{nullptr};
  UnitSpinBox* properties_layer_height_spin_{nullptr};
  UnitSpinBox* properties_layer_x_spin_{nullptr};
  UnitSpinBox* properties_layer_y_spin_{nullptr};
  QPushButton* properties_layer_link_size_button_{nullptr};
  QTimer* layer_size_apply_timer_{nullptr};
  double layer_size_ratio_{1.0};  // width / height at the last sync (link button)
  // The document and layers a pending field edit was typed for (layer_size_target_key),
  // and which pair it touched: the other pair keeps the frame's own values, which the
  // fields show rounded.
  std::vector<std::int64_t> layer_size_pending_key_;
  bool layer_size_pending_size_{false};
  bool layer_size_pending_position_{false};
  QPushButton* properties_edit_appearance_button_{nullptr};
  QLabel* active_tool_info_label_{nullptr};
  QLabel* canvas_info_label_{nullptr};
  QAction* undo_action_{nullptr};
  QAction* redo_action_{nullptr};
  QAction* view_rulers_action_{nullptr};
  QAction* view_vector_preview_action_{nullptr};
  QAction* view_flip_horizontal_action_{nullptr};
  QAction* view_flip_vertical_action_{nullptr};
  QAction* view_proof_colors_action_{nullptr};
  QAction* view_gamut_warning_action_{nullptr};
  std::shared_ptr<const CmykProofTransform> proof_display_transform_;
  // The transform CMYK Proof documents use (always simulating), cached per working space
  // and gamut flag so switching modes does not resample the gamut table.
  std::shared_ptr<const CmykProofTransform> document_proof_transform_;
  std::shared_ptr<const CmykWorkingSpace> document_proof_space_;
  bool document_proof_gamut_{false};
  QAction* view_grid_action_{nullptr};
  QAction* view_guides_action_{nullptr};
  QAction* outside_canvas_action_{nullptr};
  QAction* view_pixel_grid_action_{nullptr};
  QAction* view_painted_pixel_outline_action_{nullptr};
  QAction* view_extras_action_{nullptr};
  QAction* view_snap_action_{nullptr};
  QAction* view_lock_guides_action_{nullptr};
  QAction* view_snap_guides_action_{nullptr};
  QAction* view_snap_grid_action_{nullptr};
  QAction* view_snap_document_action_{nullptr};
  QAction* view_snap_layers_action_{nullptr};
  QAction* view_snap_selection_action_{nullptr};
  QAction* layer_blending_options_action_{nullptr};
  // Style Presets... (layer.style_presets, GitHub issue 756): the Layer Style dialog on its
  // Style Presets row, first in the styles button menu and both Layer Style submenus.
  QAction* layer_style_presets_action_{nullptr};
  QAction* layer_copy_style_action_{nullptr};
  QAction* layer_paste_style_action_{nullptr};
  QAction* layer_delete_style_action_{nullptr};
  QAction* layer_rasterize_action_{nullptr};
  QAction* image_flatten_action_{nullptr};
  QAction* layer_trace_image_action_{nullptr};
  QAction* layer_rasterize_layer_style_action_{nullptr};
  QAction* layer_clipping_mask_action_{nullptr};
  QAction* layer_convert_smart_object_action_{nullptr};
  QAction* layer_smart_object_edit_action_{nullptr};
  QAction* layer_smart_object_replace_action_{nullptr};
  QAction* layer_smart_object_export_action_{nullptr};
  QAction* layer_smart_object_via_copy_action_{nullptr};
  QAction* layer_smart_object_update_action_{nullptr};
  QAction* layer_smart_object_relink_action_{nullptr};
  QAction* layer_smart_object_embed_action_{nullptr};
  // A discoverable alias for Rasterize in the Smart Objects menus.
  QAction* layer_smart_object_to_normal_action_{nullptr};
  QAction* layer_smart_object_to_layers_action_{nullptr};
  QAction* delete_layer_mask_action_{nullptr};
  QAction* link_layer_mask_action_{nullptr};
  QAction* disable_layer_mask_action_{nullptr};
  QAction* invert_layer_mask_action_{nullptr};
  QAction* apply_layer_mask_action_{nullptr};
  QAction* edit_layer_mask_action_{nullptr};
  QAction* layer_mask_properties_action_{nullptr};
  QAction* vector_mask_properties_action_{nullptr};
  QAction* mask_overlay_action_{nullptr};
  QAction* view_layer_mask_action_{nullptr};
  QAction* channel_new_action_{nullptr};
  QAction* channel_save_selection_action_{nullptr};
  QAction* channel_load_selection_action_{nullptr};
  QAction* channel_rename_action_{nullptr};
  QAction* channel_invert_action_{nullptr};
  QAction* channel_delete_action_{nullptr};
  QAction* channel_new_layer_action_{nullptr};
  QAction* channel_new_color_layer_action_{nullptr};
  // Ctrl+2 (the composite) to Ctrl+6 (Black in CMYK Proof).
  std::array<QAction*, 5> channel_view_actions_{};
  QToolButton* mask_edit_mode_chip_{nullptr};
  // Palette (indexed) mode UI: dock panel, status chip, advisory compliance scan.
  PalettePanel* palette_panel_{nullptr};
  ColorDockPanel* color_dock_panel_{nullptr};
  // A queued look at the Color panel's new height limits, and whether its minimum is one.
  bool color_dock_limits_queued_{false};
  bool color_dock_minimum_changed_{false};
  // The right-hand panel column (panel_column.hpp) and the splitter that puts it
  // beside the document tabs; the splitter is the central widget.
  PanelColumn* panel_column_{nullptr};
  QSplitter* workspace_splitter_{nullptr};
  // The document tabs' host inside workspace_splitter_ (its first widget); its right toolbar
  // area holds the tool palette at ToolPalettePosition::BesidePanels.
  QMainWindow* workspace_canvas_host_{nullptr};
  QToolButton* palette_mode_chip_{nullptr};
  QTimer* palette_compliance_timer_{nullptr};
  bool palette_compliance_clean_{true};
  QAction* image_mode_rgb_action_{nullptr};
  QAction* image_mode_indexed_action_{nullptr};
  QAction* image_mode_cmyk_proof_action_{nullptr};
  QAction* image_mode_8_bit_action_{nullptr};
  QAction* image_mode_16_bit_action_{nullptr};
  QAction* image_mode_32_bit_action_{nullptr};
  QAction* snap_image_to_palette_action_{nullptr};
  QAction* snap_layer_to_palette_action_{nullptr};
  QAction* filter_convert_smart_filters_action_{nullptr};
  ZoomStatusBar* zoom_status_bar_{nullptr};
  ZoomPercentEdit* zoom_status_edit_{nullptr};
  QWidget* zoom_status_controls_{nullptr};  // the zoom box, its Fit button and the document info field
  StatusDocumentInfoLabel* status_document_info_label_{nullptr};
  StatusSelectionInfoLabel* status_selection_info_label_{nullptr};
  QAction* move_tool_action_{nullptr};
  QAction* type_tool_action_{nullptr};
  QAction* type_convert_to_shape_action_{nullptr};
  // Type > Flip Text on Path (docs/path-text.md): enabled only while the active layer is
  // editable text on a path (refresh_flip_text_on_path_action_state).
  QAction* type_flip_text_on_path_action_{nullptr};
  QAction* type_create_work_path_action_{nullptr};
  QMenu* type_alignment_menu_{nullptr};
  QMenu* type_direction_menu_{nullptr};
  QMenu* type_orientation_menu_{nullptr};
  QAction* type_fit_lines_action_{nullptr};
  QMenu* type_anti_alias_menu_{nullptr};
  QMenu* type_opentype_menu_{nullptr};
  QActionGroup* tool_action_group_{nullptr};
  QAction* float_document_action_{nullptr};
  QAction* window_panels_separator_{nullptr};
  QAction* window_documents_separator_{nullptr};
  std::vector<QAction*> window_panel_actions_;
  QAction* window_toolbars_separator_{nullptr};
  std::vector<QAction*> window_toolbar_actions_;  // Tool Palette, Tool Options: a fixed pair after the panels
  QAction* window_reset_panels_separator_{nullptr};
  QAction* window_show_panel_titles_action_{nullptr};
  QAction* window_reset_panels_action_{nullptr};
  QStringList default_collapsed_panels_;
  // Panels a first launch and Reset Panels leave closed (the Assets panel): opened from
  // the Window menu.
  QStringList default_hidden_panels_;
  AssetLibrary* asset_library_{nullptr};
  AssetsPanel* assets_panel_{nullptr};
  GlyphsPanel* glyphs_panel_{nullptr};
  bool glyphs_panel_sync_queued_{false};
  QAction* assets_add_selected_action_{nullptr};
  QStringList default_panel_order_;
  QList<QStringList> default_tab_groups_;
  QMenu* window_documents_menu_{nullptr};
  std::vector<QAction*> window_document_actions_;  // its entries, in session order
  QAction* duplicate_layer_to_document_action_{nullptr};
  QAction* layer_quick_export_png_action_{nullptr};
  QAction* layer_export_as_action_{nullptr};
  QAction* layer_copy_css_action_{nullptr};
  QAction* dock_document_action_{nullptr};
  QAction* consolidate_tabs_action_{nullptr};
  QAction* float_all_action_{nullptr};
  QAction* tile_windows_action_{nullptr};
  QAction* cascade_windows_action_{nullptr};
  // Tab tear-off drag state: the pressed tab and where the press happened.
  int tab_tear_press_index_{-1};
  QPoint tab_tear_press_global_;
  // Dock-on-drop: moveEvents during a user drag (re)arm this timer; when it fires
  // with the button released and the cursor in the dock zone, the float docks.
  // The candidate is a session id (the stable identity; the window may die first).
  QTimer* float_dock_check_timer_{nullptr};
  std::int64_t float_dock_candidate_session_id_{0};
  // Translucent mouse-transparent overlay over the dock zone (lazily created
  // child of document_tabs_); visible only while a float drag hovers the zone.
  QWidget* float_dock_highlight_{nullptr};
  std::vector<QAction*> document_actions_;
  std::vector<QAction*> tool_actions_;
  std::vector<QWidget*> document_widgets_;
  HotkeyRegistry hotkey_registry_;
  int preview_dialog_edit_lock_depth_{0};
  // Set by a preview dialog that lets the user inspect layers while it is open (the
  // G'MIC Filter Library): the edit lock then leaves the Layers panel's visibility eyes
  // working (LayerListWidget::set_visibility_only) instead of disabling the list.
  bool preview_lock_allows_layer_visibility_{false};
  // Set by a filter dialog that lets the selection change while it is open (local-028;
  // "Selection edits under a filter dialog" in docs/selection-tools.md): the edit lock then
  // leaves the selection tools and the Select commands live on the dialog's canvas.
  // Owned by the dialog's frame (MainWindow::apply_filter).
  struct PreviewSelectionSession {
    // The previewed layer as it was before the preview: selection undo steps recorded
    // during the dialog hold it instead of the preview pixels.
    LayerId layer_id{};
    Layer original;
    // Puts the unfiltered pixels back before a selection command reads them.
    std::function<void()> show_original;
    // Called after every selection change (and after show_original).
    std::function<void()> selection_changed;
  };
  PreviewSelectionSession* preview_selection_session_{nullptr};
  bool scanner_import_active_{false};
  QPointer<QDialog> tile_preview_window_;
  // Open PDF viewers (PdfViewerWindow, top-level children of this window).
  std::vector<QPointer<QWidget>> pdf_viewers_;
  // Set only while import_pdf_pages_from_viewer runs open_document_path.
  const PdfImportDialogStart* pdf_import_start_{nullptr};
  QPointer<QWidget> pdf_import_dialog_parent_;
  QPointer<AnimationPreviewWindow> animation_preview_window_;
  // Canvas that owns the open preview dialog; activation of any other canvas is
  // refused while the lock is held (canvas identity, not tab index: the locked
  // document may live in a float window).
  QPointer<CanvasWidget> preview_dialog_edit_lock_canvas_;
  QWidget* window_chrome_controls_{nullptr};
  QToolButton* command_search_button_{nullptr};  // after the last menu title; null on macOS
  QPointer<QFrame> command_search_popup_;
  QToolButton* maximize_button_{nullptr};
  ScreenMode screen_mode_{ScreenMode::Standard};
  std::optional<StandardScreenChrome> standard_screen_chrome_;
  QAction* screen_mode_standard_action_{nullptr};
  QAction* screen_mode_full_with_menus_action_{nullptr};
  QAction* screen_mode_full_action_{nullptr};
  QAction* screen_mode_cycle_action_{nullptr};
  QToolButton* screen_mode_button_{nullptr};
  // The canvas right-click menu's Exit Full Screen (screen_mode_context_actions).
  QAction* exit_full_screen_action_{nullptr};
  // Registered actions added to the window while Full Screen hides the bars that
  // carry them, so their shortcuts keep matching; removed again on leaving.
  QList<QPointer<QAction>> screen_mode_hosted_actions_;
  // View > Hide Panels: the bars and the column it hid, shown again on the way back.
  bool panels_hidden_{false};
  std::vector<QPointer<QWidget>> panels_hidden_by_toggle_;
  int panels_hidden_column_width_{0};
  // The Home Screen's own hiding: what it hid, shown again when a document opens. Lifted
  // around every other chrome change (Hide Panels, screen modes, Reset Panels, quit), so
  // those see and record the user's own bars. Off until the window first shows (setVisible).
  bool home_screen_chrome_hidden_{false};
  bool home_screen_chrome_ready_{false};
  std::vector<QPointer<QWidget>> home_screen_hidden_chrome_;
  int home_screen_hidden_column_width_{0};
  void set_home_screen_chrome_hidden(bool hidden);
  // The toolbars and the status bar of the Home Screen's hiding (the column is separate).
  void hide_home_screen_bars();
  bool home_screen_bars_pending_{false};
  // Takes `widget` out of the Home Screen's record and shows it: the user asked for it there.
  void release_home_screen_chrome(QWidget* widget);
  // Hides or shows the Home Screen's chrome by whether any document is open.
  void sync_home_screen_chrome();
  // Gives a re-shown panel column its own width back (the splitter hands it whatever it
  // computes).
  void restore_panel_column_width(int width);
  QAction* hide_panels_action_{nullptr};
  QAction* revert_action_{nullptr};
  // The keys that act on the view only while the canvas (or nothing that takes keys) has
  // focus: Tab and the Home/End/Page scroll commands (canvas_key_command_yields).
  std::vector<QPointer<QAction>> canvas_key_actions_;
  [[nodiscard]] bool canvas_key_command_yields(const QKeyEvent& event) const;
  void refresh_revert_action();
  void refresh_hide_panels_action();
  QWidget* screen_mode_hint_{nullptr};
  bool applying_screen_mode_{false};
  bool screen_mode_sync_pending_{false};
  // Windows: set while set_screen_mode delivers the state reports of a return from full
  // screen to maximized; changeEvent leaves the frame alone meanwhile (GitHub issue 491).
  bool settling_maximized_return_{false};
  // Windows: the normal bounds a window that came back maximized from full screen restores
  // to (Qt's normalGeometry() reports the maximized size then); cleared once it leaves
  // the maximized state.
  QRect maximized_return_normal_geometry_;
  // Since the last screen-mode change: a window-state report inside the window
  // system's transition (macOS animates into full screen) is not a user's exit.
  QElapsedTimer screen_mode_changed_timer_;
  QMenu* legacy_plugins_menu_{nullptr};
  QMenu* recent_files_menu_{nullptr};
  QMenu* recent_folders_menu_{nullptr};
  RecentListMenu recent_files_list_menu_;
  RecentListMenu recent_folders_list_menu_{nullptr, nullptr, nullptr, nullptr, true};
  // Scripting: the engine host is a QObject child of this window (created
  // lazily); the editor dialog is non-modal and window-owned.
  ScriptEngineHost* script_engine_host_{nullptr};
  QPointer<QDialog> script_editor_dialog_;
  QPointer<QDialog> scripting_guide_dialog_;
  QPointer<QDialog> ai_setup_dialog_;
  QPointer<QDialog> openai_images_dialog_;
  QPointer<QDialog> gemini_images_dialog_;
  QMenu* scripts_menu_{nullptr};
  QHash<QString, QAction*> script_actions_;  // hotkey command id -> persistent script action
  FilterRegistry filters_;
  PluginHost plugin_host_;
  std::vector<LegacyPluginEntry> legacy_plugins_;
  QMenu* gegl_filters_menu_{nullptr};
  std::shared_ptr<GeglFilterScanResult> gegl_filters_;
  int gegl_filter_scan_generation_{0};
  bool gegl_filter_scan_in_flight_{false};
  bool gegl_filters_menu_stale_{false};
  int legacy_plugin_scan_generation_{0};
  bool legacy_plugin_scan_in_flight_{false};
  bool legacy_plugin_scan_pending_{false};
  bool legacy_plugin_scan_announce_{false};
  // The parameter block each plug-in left after its last run, keyed by
  // identifier, so running it again starts from the previous settings.
  std::map<std::string, QByteArray> legacy_plugin_parameters_;
  // The plug-in whose run last completed this session (Plugins > Repeat).
  std::string last_legacy_plugin_identifier_;
  // The filter and values the G'MIC Filter Library last accepted (this session).
  std::string last_gmic_filter_id_;
  std::vector<std::string> last_gmic_values_;
  char last_gmic_input_mode_{0};
  // How long each filter's last full-quality preview took per megapixel of input (this
  // session): a filter measured as quick skips the preview's draft pass.
  std::map<std::string, double> gmic_full_ms_per_megapixel_;
  // Drafts the library dialog has put on the canvas, and where the last one landed (tests).
  std::uint64_t gmic_draft_previews_shown_{0};
  Rect gmic_last_draft_bounds_{};
  QAction* plugins_repeat_last_action_{nullptr};
  QAction* plugins_last_settings_action_{nullptr};
  // What Filter > Last Filter runs again: the filter that last completed this session,
  // with its settings. Image > Adjustments, Liquify and Smart Filter edits are not recorded.
  struct LastFilter {
    enum class Kind { None, Catalog, Gallery, Gmic, Plugin };
    Kind kind{Kind::None};
    QString name;  // shown in the menu
    FilterInvocation invocation;           // Catalog
    FilterRecipe recipe;                   // Gallery
    std::string gmic_id;                   // Gmic
    std::vector<std::string> gmic_values;  // Gmic
    char gmic_input_mode{0};               // Gmic
    std::string plugin_id;                 // Plugin
  };
  LastFilter last_filter_;
  QAction* last_filter_action_{nullptr};
  QPageLayout print_page_layout_;
  std::optional<ClipboardPayload> clipboard_;
  struct LayerStyleClipboard {
    LayerStyle style;
    std::optional<LayerBlendIf> blend_if;
    // Advanced Blending channel restriction mask; nullopt when the source
    // preserves an unsupported native 'brst' payload.
    std::optional<std::uint8_t> restricted_channels;
    // Pattern tiles the copied style references, so pasting into another
    // document can embed them there too.
    std::vector<PatternResource> patterns;
  };
  std::optional<LayerStyleClipboard> layer_style_clipboard_;
  // What Copy Shape Attributes took (#839), for this app session only: the fill, the stroke,
  // and the pattern tiles they reference so a paste into another document can embed them.
  struct ShapeAttributesClipboard {
    VectorFill fill;
    VectorStroke stroke;
    std::vector<PatternResource> patterns;
  };
  std::optional<ShapeAttributesClipboard> shape_attributes_clipboard_;
  // The folder of the last successful Relink to File, the next relink dialog's starting
  // folder for this app session only (in memory, never a settings key; GitHub issue 257).
  QString last_relink_directory_;
  // Edit in Default App watches (GitHub issue 620). source_uuids holds every uuid the
  // element had since the edit started (an update gives it a fresh one, undo brings an
  // older one back); the newest one still in the document is the edit's target.
  struct ExternalSmartObjectEdit {
    std::int64_t session_id = 0;
    std::vector<std::string> source_uuids;
    QString path;
    QString folder;
  };
  std::vector<ExternalSmartObjectEdit> external_smart_object_edits_;
  QFileSystemWatcher* external_edit_watcher_{nullptr};
  QTimer* external_edit_timer_{nullptr};
  QSet<QString> external_edit_pending_paths_;
  std::optional<QByteArray> patchy_system_clipboard_signature_;
  std::vector<LayerId> pending_layer_opacity_ids_;
  std::vector<LayerId> pending_layer_fill_opacity_ids_;
  std::vector<LayerId> pending_layer_blend_ids_;
  // The open blend list's preview: the session and selection it started on and each
  // layer's own mode, which closing the list puts back (GitHub issue 367).
  struct LayerBlendPreview {
    std::int64_t session_id{0};
    std::vector<LayerId> selection;
    std::vector<std::pair<LayerId, BlendMode>> originals;
    std::optional<BlendMode> pending_mode;
  };
  std::optional<LayerBlendPreview> layer_blend_preview_;
  std::shared_ptr<TextListPreview> text_list_preview_;  // shared only for the incomplete type
  QTimer* text_list_preview_timer_{nullptr};
  // Set while add_text_at opens hidden sessions that are not an edit of the selected text (the list
  // preview's copy, a pass over many layers): the options bar stays as the user left it.
  bool text_sessions_leave_options_bar_{false};
  // Displayed recent lists: the stored lists minus the entries the last
  // background existence check found missing. Loading never stats the disk
  // (a cold or unreachable volume would stall startup and the File menu).
  QStringList recent_files_;
  QStringList recent_folders_;
  QStringList recent_files_stored_;
  QStringList recent_folders_stored_;
  bool remember_recent_files_{true};  // as this window last read it (refresh_remember_recent_files)
  QSet<QString> recent_missing_files_;
  QSet<QString> recent_missing_folders_;
  QSet<QString> recent_confirmed_paths_;  // opened or saved since the running check started
  // Sizes in bytes of the local recent files, from the last background existence check (the
  // same stat), for the Home Screen's File size order (GitHub issue 793). Network entries are
  // never stat'ed, so they have none.
  QHash<QString, qint64> recent_file_sizes_;
  QElapsedTimer recent_check_clock_;
  bool recent_check_in_flight_{false};
  bool recent_check_pending_{false};
  std::optional<OpacityValue> pending_layer_opacity_value_;
  std::optional<int> pending_layer_fill_opacity_value_;
  CanvasTool current_tool_{CanvasTool::Brush};
  CanvasTool tool_before_eraser_toggle_{CanvasTool::Brush};
  // The current canvas holds the live size/opacity/softness for one settings
  // group; the other group's values wait here. The eraser is its own group so
  // it keeps settings independent of the other painting tools.
  BrushToolSettings stored_paint_brush_settings_{};
  BrushToolSettings stored_eraser_brush_settings_{};
  bool eraser_brush_settings_active_{false};
  int current_mixer_wet_{50};
  int current_mixer_load_{50};
  int current_mixer_mix_{50};
  int current_mixer_flow_{100};
  // Stroke Smoothing mirrors (Brush/Mixer/Eraser); persisted under the
  // tools/brushSmoothing* keys and pushed to every session's canvas.
  int current_brush_smoothing_{0};
  bool current_brush_smoothing_pulled_string_{false};
  bool current_brush_smoothing_catch_up_{true};
  bool current_brush_smoothing_catch_up_end_{true};
  bool current_brush_smoothing_zoom_adjust_{true};
  // The Brush overlay, off at 100% by default; tools/brushOverlay and tools/brushOverlayOpacity.
  bool current_brush_overlay_shown_{false};
  int current_brush_overlay_opacity_{100};
  // The Brush outline cursor, on by default; tools/brushOutline.
  bool current_brush_outline_shown_{true};
  // Brush Mode (core/paint_mode.hpp), persisted as tools/brushMode (a script paint
  // mode id) and pushed to every session's canvas.
  patchy::PaintMode current_brush_paint_mode_{};
  // Combine mode per selection tool (indexed by CanvasWidget::selection_tool_index),
  // persisted across documents; each selection tool keeps its own mode.
  std::array<SelectionMode, kSelectionToolCount> selection_modes_{
      SelectionMode::Replace, SelectionMode::Replace,
      SelectionMode::Replace, SelectionMode::Replace,
      SelectionMode::Replace, SelectionMode::Replace,
      SelectionMode::Replace, SelectionMode::Replace,
      SelectionMode::Replace, SelectionMode::Replace,
      SelectionMode::Add};  // the Selection Brush has Add and Subtract only
  MarqueeStyle current_marquee_style_{MarqueeStyle::Normal};
  int current_marquee_width_{1024};
  int current_marquee_height_{768};
  // Fixed Ratio's unitless pair, separate from the Fixed Size pixels (issue 201).
  double current_marquee_ratio_w_{1.0};
  double current_marquee_ratio_h_{1.0};
  std::vector<QWidget*> marquee_ratio_option_widgets_;
  std::vector<QWidget*> marquee_size_option_widgets_;
  // Shown for Fixed Size only (the pixel pair's swap button, GitHub issue 286).
  int current_marquee_corner_radius_{0};
  // Feather and Anti-alias per selection tool (indexed by CanvasWidget::selection_tool_index),
  // persisted as tools/<tool>Feather and tools/<tool>AntiAlias. current_selection_* mirror
  // the active selection tool's slot, which is what the canvas and the options bar hold.
  std::array<int, kSelectionToolCount> selection_feather_by_tool_{};
  std::array<bool, kSelectionToolCount> selection_antialias_by_tool_{true, true, true, true, true, true,
                                                                    true, true, true, true, true};
  int current_selection_feather_radius_{0};
  bool current_selection_antialias_{true};
  double current_crop_ratio_w_{0.0};
  double current_crop_ratio_h_{0.0};
  // tools/cropStyle: 0 = Ratio (the fields constrain), 1 = Size (the fields
  // show and set the box). Size mode runs the canvas with no ratio; the
  // remembered ratio comes back with Ratio mode (effective_crop_ratio_*).
  int current_crop_style_{0};
  // tools/cropDeletePixels (default on) and tools/cropDeleteLayers (default
  // off): see crop_delete_pixels_check_ / crop_delete_layers_check_.
  bool current_crop_delete_pixels_{true};
  bool current_crop_delete_layers_{false};
  // tools/perspectiveCropShowGrid (default on): every canvas draws the grid with it.
  bool current_perspective_crop_show_grid_{true};
  // Red Eye Pupil Size and Darken Amount (tools/redEyePupilSize, tools/redEyeDarkenAmount).
  int current_red_eye_pupil_size_{50};
  int current_red_eye_darken_amount_{50};
  // Color Replacement (settings keys tools/colorReplaceMode, ...Sampling, ...Limits as tokens,
  // ...Tolerance, ...AntiAlias).
  patchy::ColorReplaceOptions current_color_replace_options_{};
  patchy::ColorReplaceSampling current_color_replace_sampling_{patchy::ColorReplaceSampling::Continuous};
  // Background Eraser (settings keys tools/backgroundEraserSampling and ...Limits as tokens,
  // ...Tolerance) and Magic Eraser (tools/magicEraserTolerance, ...AntiAlias, ...Contiguous,
  // ...SampleAllLayers, ...Opacity).
  patchy::BackgroundEraserOptions current_background_eraser_options_{};
  patchy::ColorMatchSampling current_background_eraser_sampling_{patchy::ColorMatchSampling::Continuous};
  MagicEraserOptions current_magic_eraser_options_{};
  // tools/cropShowCroppedArea, tools/cropShieldEnabled, tools/cropShieldColor
  // and tools/cropShieldOpacity; every canvas draws with these.
  CropOverlayOptions current_crop_overlay_options_;
  // tools/cropOverlay (a token; the mirror is the CanvasWidget::CropOverlay
  // index, Rule of Thirds by default), tools/cropOverlayOrientation (0-3) and
  // tools/cropOverlayShow ("always" or "dragging").
  int current_crop_overlay_{1};
  int current_crop_overlay_orientation_{0};
  bool current_crop_overlay_while_dragging_{false};
  int current_shape_corner_radius_{0};
  // The Rectangle and Ellipse tools' Pixels-mode options (GitHub issue 716): the draw mode,
  // the fill and stroke colors, dashes, alignment and the Style with its size pairs, with
  // the controls that set them (ui/shape_pixel_options.hpp). Made by build_options_bar.
  std::unique_ptr<ShapePixelOptions> shape_pixel_options_;
  VectorToolMode current_vector_tool_mode_{VectorToolMode::Shape};
  bool current_pen_auto_add_delete_{true};
  int current_fill_opacity_{100};
  int current_fill_softness_{0};
  int current_fill_tolerance_{32};
  bool current_fill_contiguous_{true};
  bool current_zoom_scrubby_{false};
  bool current_zoom_tool_zooms_out_{false};
  int current_quick_select_size_{30};
  // Selection Brush (GitHub issue 801): Size, Hardness, Opacity and the selection tint, pushed to every
  // canvas. The tint's default is Quick Mask's red at 50%.
  int current_selection_brush_size_{patchy::kDefaultSelectionBrushSize};
  int current_selection_brush_hardness_{patchy::kDefaultSelectionBrushHardness};
  QColor current_selection_brush_overlay_color_{255, 0, 0};  // color-literal-ok: the user's overlay color
  int current_selection_brush_overlay_opacity_{50};
  int current_selection_brush_opacity_{100};
  bool current_quick_select_sample_all_layers_{false};
  bool current_quick_select_enhance_edge_{false};
  bool current_object_select_sample_all_layers_{true};
  TransformInterpolation current_transform_interpolation_{
      TransformInterpolation::Bicubic};
  int current_polygon_sides_{5};
  int current_polygon_star_inset_{0};
  int current_polygon_corner_radius_{0};
  // The Polygon tool's star values (GitHub #820): no options-bar field, set from the
  // Properties rows of a selected star while the Polygon tool is active.
  int current_polygon_inner_radius_{0};
  int current_polygon_left_curve_{0};
  int current_polygon_right_curve_{0};
  // The Polygon bar's three fields, and whether one of them is applying its own edit (the
  // fields are then not read back from the selected polygon, GitHub #810).
  QSpinBox* polygon_sides_spin_{nullptr};
  QSpinBox* polygon_star_inset_spin_{nullptr};
  QSpinBox* polygon_corner_radius_spin_{nullptr};
  // The Polygon bar field whose edit is being applied, so it is not read back meanwhile.
  QSpinBox* polygon_option_edit_field_{nullptr};
  QColor foreground_color_{Qt::black};
  QColor background_color_{Qt::white};
  // The pair's Intensity in stops (core/hdr_color.hpp), carried across canvases like the
  // colors; never saved.
  patchy::PaintIntensity paint_intensity_{};
  // canvas_'s colors right after the pair was applied or last stashed: a difference
  // is a change made on the canvas. A palette document snaps its copy, which must
  // not count as a change of the pair.
  QColor canvas_applied_foreground_;
  QColor canvas_applied_background_;
  // A Color panel drag defers the settings write (a whole Patchy.ini rewrite) and the
  // gradient preview's restyle to its release; per move they made the drag lag (GitHub
  // issue 464).
  bool color_settings_save_pending_{false};
  bool color_window_drag_active_{false};
  bool gradient_controls_refresh_pending_{false};
  // Full paint mirrors (None/Solid/Gradient/Pattern) for the options-bar
  // fill/stroke pickers; VectorFill's defaults are solid black, matching the
  // historical QColor mirrors. Sticky like Photoshop: selecting a shape layer
  // syncs these, and they seed the next new shape.
  patchy::VectorFill current_vector_fill_{};
  bool current_vector_stroke_enabled_{false};
  patchy::VectorFill current_vector_stroke_paint_{};
  double current_vector_stroke_width_{3.0};
  patchy::StrokeDashPreset current_vector_stroke_dash_preset_{patchy::StrokeDashPreset::Solid};
  // Align, Caps, Corners, dashes and offset for new shapes once a saved stroke preset was
  // picked (persisted as tools/vectorStrokeStyle); unset, new shapes use the dash preset
  // and Inside alignment. Only those line fields are used.
  std::optional<patchy::VectorStroke> current_vector_stroke_style_;
  // Library storage ids of the last PICKED gradient presets (persisted; a
  // custom gradient synced from a layer lives only for the session).
  QString current_vector_fill_gradient_id_;
  QString current_vector_stroke_gradient_id_;
  double current_vector_line_weight_{4.0};
  // 0 = New Layer; 1..4 = PathCombineOp Add / Subtract / Intersect / Xor
  // applied to the active shape layer or work path (session-only).
  int current_vector_combine_index_{0};
  QComboBox* vector_mode_combo_{nullptr};
  QComboBox* custom_shape_combo_{nullptr};
  // Last accepted Create <Shape> dialog values per tool (session-only, like
  // Photoshop's remembered dialog values); keyed by the CanvasTool value.
  struct ShapeCreateMemory {
    double width{100.0};
    double height{100.0};
    bool from_center{false};
    // Rectangle: the last accepted corner radii, offered again while the
    // options-bar Radius still reads what it did then (`radii_from`).
    std::optional<std::array<double, 4>> corner_radii;
    int radii_from{0};
  };
  std::unordered_map<int, ShapeCreateMemory> shape_create_memory_;
  bool current_line_arrow_start_{false};
  bool current_line_arrow_end_{false};
  QToolButton* vector_fill_swatch_button_{nullptr};
  QToolButton* vector_stroke_swatch_button_{nullptr};
  QComboBox* vector_stroke_dash_combo_{nullptr};
  // The open options-bar gesture on the selected shapes (queue_shape_appearance_edit) and
  // the timer that ends it a quarter second after its last value.
  std::shared_ptr<OptionsBarShapeEdit> options_bar_shape_edit_;
  QTimer* vector_appearance_apply_timer_{nullptr};
  // Set while the gesture's first value records its undo step: the snapshot flushes pending
  // edits (push_undo_snapshot), which must not end the gesture that is making it.
  bool options_bar_shape_edit_committing_{false};
  // The live-shape field (Polygon Sides and the like) whose values share an undo step.
  struct LiveShapeFieldRun {
    QPointer<const QObject> field;
    std::uint64_t token{0};
    QElapsedTimer last_value;
  };
  LiveShapeFieldRun live_shape_field_run_;
  // The layer as it was before a live Gradient Fill handle drag (GitHub issue 663), for
  // the drag's serial in its session; Commit and Cancel put it back first.
  struct GradientFillHandlePreview {
    std::int64_t session_id{0};
    LayerId layer_id{0};
    std::uint64_t serial{0};
    Layer original;
    // The rectangle the placement is measured over (fixed while the gradient alone changes).
    Rect gradient_bounds;
    // False while every preview went to the canvas's view-resolution preview (GitHub #714):
    // the layer still is `original` and there is nothing to put back.
    bool document_touched{false};
  };
  std::optional<GradientFillHandlePreview> gradient_fill_handle_preview_;
  // The layer as it was before a live resize-handle drag (GitHub issue 690), for the
  // drag's serial in its session; every preview, Commit and Cancel start from it.
  struct ShapeResizePreview {
    std::int64_t session_id{0};
    LayerId layer_id{0};
    std::uint64_t serial{0};
    Layer original;
  };
  std::optional<ShapeResizePreview> shape_resize_preview_;
  // The work or saved path as it was before a live box drag in Path mode (GitHub issue 716).
  struct ShapePathPreview {
    std::int64_t session_id{0};
    DocumentPathId path_id{0};
    std::uint64_t serial{0};
    DocumentPath original;
  };
  std::optional<ShapePathPreview> shape_path_preview_;
  std::uint64_t gradient_fill_stop_color_serial_{0};
  UnitSpinBox* vector_shape_width_spin_{nullptr};
  UnitSpinBox* vector_shape_height_spin_{nullptr};
  QPushButton* vector_shape_link_size_button_{nullptr};
  QToolButton* vector_appearance_button_{nullptr};
  // The open size-field gesture and the timer that ends it a quarter second after its last value.
  std::shared_ptr<ShapeSizeEdit> shape_size_edit_;
  QTimer* vector_shape_size_apply_timer_{nullptr};
  // Ends a gesture on a live-shape field of the options bar or the Properties panel: the
  // stay-open Shape Appearance window reads the shape again then, once (GitHub #834).
  QTimer* live_shape_field_end_timer_{nullptr};
  // The tool colors the Shape Appearance window was last asked to show (refresh_color_buttons).
  std::optional<std::pair<QRgb, QRgb>> shape_appearance_window_colors_;
  void schedule_live_shape_field_end();
  double vector_shape_size_ratio_{1.0};  // width / height at the last sync (link button)
  // Per-mode refinement of the shape tools' options bar, applied after the
  // per-tool pass in refresh_options_bar: raster-only controls hide in the
  // vector modes, appearance controls show only in Shape mode, combine/weight
  // in both vector modes.
  std::vector<QWidget*> vector_pixel_only_option_widgets_;
  std::vector<QWidget*> vector_shape_mode_option_widgets_;
  std::vector<QWidget*> vector_shape_size_option_widgets_;
  std::vector<QWidget*> vector_vector_mode_option_widgets_;
  int current_healing_diffusion_{5};
  QString current_pattern_stamp_pattern_id_;
  bool current_pattern_stamp_aligned_{true};
  int current_local_adjustment_strength_{50};
  int current_smudge_strength_{50};  // GitHub issue 675; settings key tools/smudgeStrength
  LocalToneRange current_local_tone_range_{LocalToneRange::Midtones};
  bool current_local_protect_tones_{true};
  SpongeMode current_sponge_mode_{SpongeMode::Desaturate};
  bool current_sponge_vibrance_{true};
  int current_eyedropper_sample_size_{1};
  SampleLayers current_eyedropper_sample_layers_{SampleLayers::AllLayers};
  bool current_eyedropper_picks_background_{false};
  bool current_eyedropper_show_sample_ring_{true};
  bool current_eyedropper_picks_opacity_{false};
  bool picked_opacity_save_pending_{false};  // a held pick set Opacity: saved when it ends
  bool view_rulers_visible_{false};
  MeasurementUnit ruler_unit_{MeasurementUnit::Pixels};
  std::vector<QPointer<UnitSpinBox>> ruler_unit_fields_;
  bool show_outside_canvas_{false};
  bool view_grid_visible_{false};
  bool view_guides_visible_{true};
  bool view_pixel_grid_visible_{true};
  // view/pixelGridMinZoom (GitHub issue 600): the pixel grid threshold in view-zoom percent.
  // Persisted identifier.
  int view_pixel_grid_min_zoom_percent_{kDefaultPixelGridMinZoomPercent};
  // View > Show > Painted Pixel Outline and its color and width
  // (view/paintedPixelOutline*, docs/painted-pixel-outline.md).
  bool view_painted_pixel_outline_visible_{false};
  PaintedPixelOutlineStyle view_painted_pixel_outline_style_;
  // Photoshop's View > Show > Target Path (Ctrl+Shift+H). Deliberately NOT
  // persisted: every launch starts visible, like Photoshop.
  bool view_target_path_visible_{true};
  // View > Show > Selection Edges; not persisted, like Target Path.
  bool view_selection_edges_shown_{true};
  // Which overlays View > Extras covers (view/extras/*, docs/view-navigation.md "Extras").
  std::uint32_t view_extras_covered_{kAllViewExtras};
  bool view_vector_preview_enabled_{false};
  std::set<QString> vector_preview_notices_shown_;
  bool view_guides_locked_{false};
  bool view_snap_enabled_{true};
  bool view_snap_to_guides_{true};
  bool view_snap_to_grid_{true};
  bool view_snap_to_document_{true};
  bool view_snap_to_layers_{true};
  bool view_snap_to_selection_{true};
  int view_grid_spacing_32_{576};
  int view_grid_subdivisions_{4};
  int view_grid_style_{0};
  QColor view_grid_color_{78, 154, 255, 105};
  std::optional<QColor> view_canvas_backdrop_color_;
  QColor view_guide_color_{255, 70, 180, 230};
  PenInputSettings pen_input_settings_{};
  bool wheel_zooms_{kWheelZoomsDefault};
  ScrollDevicePreference scroll_device_{kScrollDeviceDefault};
  bool shift_keeps_transform_aspect_{false};
  // view/showTransformValues: the on-canvas readout beside the pointer during
  // Move and Free Transform drags. Persisted identifier.
  bool show_transform_drag_values_{true};
  // input/snapTransformsToPixelGrid: numeric Free Transform entries land on whole
  // pixels (Photoshop's default). Persisted identifier.
  bool snap_transforms_to_pixel_grid_{true};
  // input/escapeCommitsText: Esc applies a text edit instead of canceling it (Photoshop's
  // "Use ESC key to commit text", GitHub issue 173). On by default (issue 415). Persisted
  // identifier.
  bool escape_commits_text_{true};
  // input/startListsWhileTyping: "- ", "1. " and the like at the start of a paragraph become a list
  // (GitHub issue 899). Persisted identifier.
  bool starts_lists_while_typing_{true};
  // view/previewFontsOnCanvas: the options bar's open font and style lists show the entry pointed
  // at on the canvas (GitHub issue 887). Persisted identifier.
  bool previews_fonts_on_canvas_{true};
  bool zoom_layer_thumbnails_to_content_{true};
  // view/layerThumbnailSize (kLayerThumbnailSizeSettingsKey). Persisted identifier.
  LayerThumbnailSize layer_thumbnail_size_{kDefaultLayerThumbnailSize};
  std::array<QAction*, 4> layer_thumbnail_size_actions_{};
  // layerThumbnailBoundsLayerAction, layerThumbnailBoundsDocumentAction (#481).
  std::array<QAction*, 2> layer_thumbnail_bounds_actions_{};
  // layersPanel/compactRows, rowTooltips, rowColor, showFill (GitHub issue 680). Persisted identifiers.
  LayerRowOptions layer_row_options_{};
  // The rows were built with the folder-arrow slot reserved (#386 follow-up).
  bool layer_list_arrow_column_{false};
  std::vector<std::pair<QWidget*, std::vector<CanvasTool>>> option_actions_;
  std::vector<QWidget*> transform_option_actions_;
  std::vector<QWidget*> warp_option_actions_;
  std::vector<QWidget*> transform_session_actions_;
  OptionsFlowContainer* options_flow_container_{nullptr};
  // refresh_options_bar_rows() rebuilds the per-tool rows only when this key changes.
  qint64 options_bar_rows_key_{-1};
  // Each tool's index into those rows, for the per-tool slider collapse.
  std::vector<std::pair<CanvasTool, int>> options_bar_tool_rows_;
  std::vector<std::function<void()>> retranslation_callbacks_;
  bool updating_transform_controls_{false};
  bool updating_layer_controls_{false};
  bool updating_layer_list_{false};
  bool pending_layer_opacity_edit_active_{false};
  bool pending_layer_fill_opacity_edit_active_{false};
  bool pending_layer_blend_edit_active_{false};
  // 0 until update_right_dock_minimum_width() measures the layers panel.
  int right_dock_minimum_width_{0};
  // The narrowest column width at which the Layers panel fits whole, every row
  // wrapped (GitHub issue 199); 0 until measured with right_dock_minimum_width_.
  int right_dock_compact_width_{0};
  // The Layers panel layout's minimum height when its last layout request came
  // in; rows wrapping in a narrow column raise it.
  int layers_panel_minimum_height_{0};
  // The Layers panel's own floor before its content raises it (240 px, lowered by the
  // screen fit); refresh_layers_panel_floor sets the larger of the two on the panel.
  int layers_panel_floor_{240};
  void refresh_layers_panel_floor();
  // -1 until the chrome around the layers panel is measured from the laid-out
  // column; 0 is a valid measurement.
  int right_dock_chrome_width_{-1};
  // 0 until the column is set to an exact width (the content-fit width at
  // startup, or the width the user or a script picked).
  int right_dock_pinned_width_{0};
  // True until the user or a script picks a width: the column then tracks
  // right_dock_minimum_width_.
  bool right_dock_width_follows_minimum_{true};
  bool spacebar_canvas_pan_down_{false};
  bool spacebar_canvas_pan_dragging_{false};
  // The drag in flight was pressed on the canvas, which then owns it (pan, zoom marquee or
  // live zoom); one pressed over a panel is the window's pan.
  bool spacebar_canvas_pan_drag_on_canvas_{false};
  // The pointer was last seen over the active canvas (its enter, leave and mouse events).
  bool spacebar_canvas_pan_pointer_on_canvas_{false};
  bool spacebar_canvas_pan_cursor_active_{false};
  bool canvas_pen_cursor_active_{false};
  QTimer* pen_hover_tooltip_timer_{nullptr};
  QPointer<QWidget> pen_hover_tooltip_widget_;
  QPoint pen_hover_tooltip_global_pos_;
  bool native_resizable_frame_applied_{false};
  // clipboard_text_names_file_paths's answer and the clipboard change number it holds for
  // (0: nothing remembered).
  quint32 clipboard_paths_change_number_{0};
  bool clipboard_text_names_paths_{false};
  bool native_frame_geometry_resynced_{false};
  bool wayland_first_show_clamped_{false};
  // A restored maximized state on Wayland is requested after the first show (issue 132).
  bool wayland_maximize_on_first_show_{false};
  // Tests stand in a short screen: a positive value replaces the screen-derived budget.
  int available_window_height_override_{-1};
  bool pending_layer_thumbnail_refresh_{false};
  bool pending_channel_thumbnail_refresh_{false};
  bool chrome_resizing_{false};
  bool chrome_resize_cursor_active_{false};
  Qt::Edges chrome_resize_edges_;
  QPoint chrome_resize_start_global_;
  QRect chrome_resize_start_geometry_;
  bool chrome_dragging_{false};
  QPoint chrome_drag_position_;
  // Qt-level title-bar press: nothing happens until the pointer travels past the drag
  // threshold (then a system move, or Qt's own drag), so a plain click leaves the window
  // where and as it is, and a double-click never fights a compositor grab.
  bool chrome_title_press_pending_{false};
  QPoint chrome_drag_press_global_;
  // Set at the top of ~MainWindow, before members are destroyed. Teardown-time focus
  // changes (the window close delivers a focus-out while child widgets are still alive)
  // otherwise run the inline-text-editor commit path against destroyed members. Read
  // only as an early-out guard; a bool stays trivially readable through teardown.
  bool shutting_down_{false};
  // Open batch nesting and the prompts held for its end (GitHub issue 624).
  int open_batch_depth_{0};
  std::vector<std::pair<std::int64_t, std::function<void()>>> held_open_prompts_;
  // The sessions that got an import note during the open batch, in open order (issue 781).
  std::vector<std::int64_t> open_batch_noted_sessions_;
  // CLI automation (run_cli_export): suppress interactive prompts on the open/edit/save
  // paths so an unattended run can never block on a dialog.
  bool cli_automation_mode_{false};
  // run_save_write calls pumping events while the writer reads the document.
  int save_write_pumps_active_{0};
  // One-click update (docs/auto-update.md). can_install_update is true for an update whose
  // manifest entry pins an installer, on a copy the Windows installer made, or pins an
  // AppImage, on an AppImage whose folder is writable.
  // download_and_install_update fetches it behind a progress dialog, then close()s; the
  // accepted closeEvent starts the installer from pending_update_install_, and a cancelled
  // close drops it. The three members below are MainWindowTestAccess seams.
  [[nodiscard]] bool can_install_update(const UpdateInfo& update) const;
  void download_and_install_update(const UpdateInfo& update);
  // Says why the installer was not run (checksum, signature, could not start) and offers
  // the browser download.
  void show_update_launch_failure(const UpdateLaunchResult& result, const QUrl& browser_download_url);
  // Ends the event loop once the update close went through, instead of leaving the quit to
  // Qt's quit on the last window's close (a posted event that a window shown in the meantime
  // deletes). Before app.exec() this has no loop to end: main.cpp skips exec() when the
  // window was closed during startup (the October 2026 update ghost, a file given on the
  // command line still opening). Tests observe the request through
  // application_exit_hook_for_tests_.
  void request_application_exit();
  std::optional<UpdateInstallerLaunch> pending_update_install_;
  std::optional<bool> self_update_override_for_tests_;
  // MainWindowTestAccess: stands in for running_copy_installed_by_homebrew() (macOS prompt).
  std::optional<bool> homebrew_install_override_for_tests_;
  QAction* appimage_menu_entry_action_{nullptr};
  // The open startup offer; while it shows, the central widget is a holder with the bar
  // above workspace_splitter_.
  QPointer<QFrame> appimage_menu_entry_offer_bar_;
  // MainWindowTestAccess: stands in for $APPDIR/usr/share (the AppImage's own desktop file
  // and icons) and skips the desktop cache refresh tools.
  QString appimage_bundled_share_for_tests_;
  QString update_download_folder_for_tests_;
  std::function<UpdateLaunchResult(const UpdateInstallerLaunch&)> update_installer_launcher_for_tests_;
  std::function<void()> application_exit_hook_for_tests_;
  // Cache behind history_retained_bytes(); see enforce_history_memory_budget.
  std::size_t last_history_retained_bytes_{0};
};

}  // namespace patchy::ui
