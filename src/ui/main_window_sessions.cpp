// MainWindow's document session/tab/float-window management, split out of
// main_window.cpp: session add/activate/close paths, the float-window
// machinery (float/dock/tear-off/consolidate/tile/cascade and drag-to-dock),
// and the session lookup/title/modified helpers. Pure function moves from
// main_window.cpp; behavior must stay identical.

#include "ui/main_window.hpp"
#include "ui/command_search.hpp"
#include "ui/localization.hpp"
#include "ui/qt_paths.hpp"
#include "ui/theme_script_host.hpp"
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QStatusBar>
#include <QWindow>
#include "ui/canvas_widget.hpp"
#include "ui/document_save_coordinator.hpp"
#include "ui/main_window_shared.hpp"
#include "ui/custom_shape_library.hpp"

#include "core/smart_object.hpp"
#include "core/layer_tree.hpp"
#include "ui/brush_dynamics_popup.hpp"
#include "ui/brush_presets.hpp"
#include "ui/brush_tip_manager_dialog.hpp"
#include "ui/filter_workflows.hpp"
#include "ui/dialog_utils.hpp"
#ifdef Q_OS_WASM
#include "ui/desktop_only_feature.hpp"
#include "ui/wasm_leave_prompt.hpp"
#endif
#include "ui/document_float_window.hpp"
#include "ui/color_panel.hpp"
#include "ui/layer_style_dialog.hpp"
#include "ui/layer_list_widget.hpp"
#include "ui/scanner_import.hpp"
#include "ui/shape_pixel_options.hpp"
#include "ui/animation_preview_window.hpp"
#include "ui/tile_preview_window.hpp"
#include "ui/warp_text_dialog.hpp"
#include "ui/zoom_status_bar.hpp"
#include "ui/start_panel.hpp"
#include "ui/theme_palette.hpp"

#include <QAction>
#include <QApplication>
#include <QCursor>
#include <QDir>
#include <QEvent>
#include <QEventLoop>
#include <QGuiApplication>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPoint>
#include <QProgressDialog>
#include <QPushButton>
#include <QRect>
#include <QScopeGuard>
#include <QSignalBlocker>
#include <QSize>
#include <QSpinBox>
#include <QString>
#include <QStringLiteral>
#include <QTabBar>
#include <QTimer>
#include <QWidget>
#include <Qt>
#include <QtGlobal>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <iterator>
#include <memory>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>


// Icon resources live in the static patchy_ui library; force registration before first use.
int qInitResources_icons();

namespace patchy::ui {

void MainWindow::apply_opening_view(DocumentSession& target_session) {
  if (target_session.canvas == nullptr || target_session.canvas != canvas_) {
    target_session.fit_view_on_first_activation = true;
    return;
  }
  canvas_->fit_to_view_without_enlarging();
  const auto session_id = target_session.session_id;
  QTimer::singleShot(0, this, [this, session_id] {
    if (auto* settled = session_with_id(session_id); settled != nullptr && settled->canvas == canvas_) {
      canvas_->fit_to_view_without_enlarging();
    }
  });
}

void MainWindow::add_document_session(Document document, QString title, QString path,
                                      QString initial_history_label, SessionActivation activation,
                                      const std::function<void(DocumentSession&)>& before_activation) {
  // A background session needs an active document to stay behind; with none, it is
  // simply the first session and activates like any other.
  const bool background = activation == SessionActivation::Background && canvas_ != nullptr;
  if (!background) {
    // The thumbnail cache is scoped to the active document; layer ids restart
    // per document, so entries must never leak across tabs. The outgoing document's
    // tiles are parked for its return (GitHub issue 853).
    if (const auto* outgoing = active_session(); outgoing != nullptr) {
      park_layer_thumbnail_cache(outgoing->session_id);
    }
    layer_thumbnail_cache_.clear();
    channel_thumbnail_cache_.clear();
  }
  auto session = std::make_unique<DocumentSession>();
  session->fit_view_on_first_activation = background;
  session->session_id = next_session_id_++;
  session->document = std::move(document);
  // Before the first render, and before anything could count as an edit (GitHub issue 755).
  (void)adopt_library_patterns(session->document);
  if (session->document.guides().empty() && session->document.grid_settings().horizontal_cycle_32 == 576 &&
      session->document.grid_settings().vertical_cycle_32 == 576) {
    session->document.grid_settings().horizontal_cycle_32 = view_grid_spacing_32_;
    session->document.grid_settings().vertical_cycle_32 = view_grid_spacing_32_;
  }
  // A title is data: it names the tab and becomes the suggested file name, so a translated
  // default such as "Untitled-1" loses its direction isolate here.
  session->title = without_direction_isolates(std::move(title));
  session->path = std::move(path);
  collect_initially_collapsed_layer_groups(session->document.layers(), session->collapsed_layer_groups);
  collect_initial_layer_fx_disclosure(session->document.layers(), session->expanded_layer_effects,
                                      session->collapsed_smart_filters);
  session->canvas = new CanvasWidget(document_tabs_);
  session->canvas->setAcceptDrops(true);
  session->canvas->installEventFilter(this);
  configure_canvas(session->canvas);
  session->canvas->set_document(&session->document);
  const bool used_default_tool_settings = canvas_ == nullptr;
  if (!used_default_tool_settings) {
    session->canvas->set_brush_size(canvas_->brush_size());
    session->canvas->set_brush_opacity(canvas_->brush_opacity_value());
    session->canvas->set_brush_flow(canvas_->brush_flow());
    session->canvas->set_brush_softness(canvas_->brush_softness());
    session->canvas->set_brush_build_up(canvas_->brush_build_up());
    session->canvas->set_wand_tolerance(canvas_->wand_tolerance());
    session->canvas->set_wand_contiguous(canvas_->wand_contiguous());
    session->canvas->set_wand_sample_all_layers(canvas_->wand_sample_all_layers());
    session->canvas->set_wand_sample_size(canvas_->wand_sample_size());
    session->canvas->set_magnetic_lasso_width(canvas_->magnetic_lasso_width());
    session->canvas->set_magnetic_lasso_edge_contrast(canvas_->magnetic_lasso_edge_contrast());
    session->canvas->set_magnetic_lasso_frequency(canvas_->magnetic_lasso_frequency());
    session->canvas->set_clone_aligned(canvas_->clone_aligned());
    session->canvas->set_retouch_sample_layers(canvas_->retouch_sample_layers());
    session->canvas->set_retouch_ignore_adjustments(canvas_->retouch_ignore_adjustments());
    session->canvas->set_healing_mode(canvas_->healing_mode());
    session->canvas->set_crop_ratio(canvas_->crop_ratio_width(), canvas_->crop_ratio_height());
    session->canvas->set_patch_tool_mode(canvas_->patch_tool_mode());
    session->canvas->set_patch_tool_transparent(canvas_->patch_tool_transparent());
    session->canvas->set_content_aware_move_mode(canvas_->content_aware_move_mode());
    session->canvas->set_content_aware_move_destination(canvas_->content_aware_move_destination());
    session->canvas->set_content_aware_move_object_selection(canvas_->content_aware_move_object_selection());
    session->canvas->set_healing_diffusion(current_healing_diffusion_);
    session->canvas->set_local_adjustment_strength(current_local_adjustment_strength_);
    session->canvas->set_smudge_strength(current_smudge_strength_);
    session->canvas->set_local_tone_range(current_local_tone_range_);
    session->canvas->set_local_protect_tones(current_local_protect_tones_);
    session->canvas->set_sponge_mode(current_sponge_mode_);
    session->canvas->set_sponge_vibrance(current_sponge_vibrance_);
    session->canvas->set_color_replace_options(current_color_replace_options_);
    session->canvas->set_color_replace_sampling(current_color_replace_sampling_);
  session->canvas->set_background_eraser_options(current_background_eraser_options_);
  session->canvas->set_background_eraser_sampling(current_background_eraser_sampling_);
  session->canvas->set_magic_eraser_options(current_magic_eraser_options_);
    session->canvas->set_background_eraser_options(current_background_eraser_options_);
    session->canvas->set_background_eraser_sampling(current_background_eraser_sampling_);
    session->canvas->set_magic_eraser_options(current_magic_eraser_options_);
    session->canvas->set_eyedropper_sample_size(current_eyedropper_sample_size_);
    session->canvas->set_eyedropper_sample_layers(current_eyedropper_sample_layers_);
    session->canvas->set_eyedropper_picks_background(current_eyedropper_picks_background_);
    session->canvas->set_eyedropper_show_sample_ring(current_eyedropper_show_sample_ring_);
    session->canvas->set_gradient_method(canvas_->gradient_method());
    session->canvas->set_gradient_tool_mode(canvas_->gradient_tool_mode());
    session->canvas->set_gradient_reverse(canvas_->gradient_reverse());
    session->canvas->set_gradient_opacity(canvas_->gradient_opacity());
    session->canvas->set_gradient_definition(canvas_->gradient_definition());
    session->canvas->set_show_transform_controls(canvas_->show_transform_controls());
  } else if (const auto* preset = find_brush_preset(default_startup_brush_preset_id()); preset != nullptr) {
    apply_brush_preset(*session->canvas, *preset);
  }
  if (move_auto_select_check_ != nullptr) {
    session->canvas->set_auto_select_layer(move_auto_select_check_->isChecked());
  }
  if (move_auto_select_target_combo_ != nullptr) {
    session->canvas->set_auto_select_target(move_auto_select_target_from_token(
        move_auto_select_target_combo_->currentData().toString()));
  }
  if (move_show_transform_controls_check_ != nullptr) {
    session->canvas->set_show_transform_controls(move_show_transform_controls_check_->isChecked());
  }
  if (clone_aligned_check_ != nullptr) {
    session->canvas->set_clone_aligned(clone_aligned_check_->isChecked());
  }
  session->canvas->set_clone_overlay_shown(current_clone_overlay_shown_);
  session->canvas->set_clone_overlay_opacity(current_clone_overlay_opacity_);
  session->canvas->set_brush_overlay_shown(current_brush_overlay_shown_);
  session->canvas->set_brush_overlay_opacity(current_brush_overlay_opacity_);
  session->canvas->set_brush_outline_shown(current_brush_outline_shown_);
  if (retouch_sample_layers_combo_ != nullptr) {
    session->canvas->set_retouch_sample_layers(
        sample_layers_from_settings(retouch_sample_layers_combo_->currentData().toString().toStdString(), std::nullopt));
  }
  if (retouch_ignore_adjustments_check_ != nullptr) {
    session->canvas->set_retouch_ignore_adjustments(retouch_ignore_adjustments_check_->isChecked());
  }
  if (healing_mode_combo_ != nullptr) {
    session->canvas->set_healing_mode(static_cast<HealingMode>(healing_mode_combo_->currentData().toInt()));
  }
  session->canvas->set_crop_ratio(effective_crop_ratio_width(), effective_crop_ratio_height());
  session->canvas->set_crop_overlay_options(current_crop_overlay_options_);
  session->canvas->set_perspective_crop_show_grid(current_perspective_crop_show_grid_);
  session->canvas->set_red_eye_pupil_size(current_red_eye_pupil_size_);
  session->canvas->set_red_eye_darken_amount(current_red_eye_darken_amount_);
  session->canvas->set_crop_keep_proportions(crop_size_link_active());
  session->canvas->set_crop_overlay(static_cast<CanvasWidget::CropOverlay>(current_crop_overlay_),
                                    current_crop_overlay_orientation_, current_crop_overlay_while_dragging_);
  if (patch_mode_combo_ != nullptr) {
    session->canvas->set_patch_tool_mode(
        static_cast<CanvasWidget::PatchToolMode>(patch_mode_combo_->currentData().toInt()));
  }
  if (patch_transparent_check_ != nullptr) {
    session->canvas->set_patch_tool_transparent(patch_transparent_check_->isChecked());
  }
  if (content_aware_move_mode_combo_ != nullptr) {
    session->canvas->set_content_aware_move_mode(
        static_cast<CanvasWidget::ContentAwareMoveMode>(content_aware_move_mode_combo_->currentData().toInt()));
  }
  if (content_aware_move_destination_combo_ != nullptr) {
    session->canvas->set_content_aware_move_destination(static_cast<CanvasWidget::ContentAwareMoveDestination>(
        content_aware_move_destination_combo_->currentData().toInt()));
  }
  if (content_aware_move_object_selection_check_ != nullptr) {
    session->canvas->set_content_aware_move_object_selection(content_aware_move_object_selection_check_->isChecked());
  }
  session->canvas->set_healing_diffusion(current_healing_diffusion_);
  session->canvas->set_local_adjustment_strength(current_local_adjustment_strength_);
  session->canvas->set_smudge_strength(current_smudge_strength_);
  session->canvas->set_local_tone_range(current_local_tone_range_);
  session->canvas->set_local_protect_tones(current_local_protect_tones_);
  session->canvas->set_sponge_mode(current_sponge_mode_);
  session->canvas->set_sponge_vibrance(current_sponge_vibrance_);
  session->canvas->set_color_replace_options(current_color_replace_options_);
  session->canvas->set_color_replace_sampling(current_color_replace_sampling_);
  session->canvas->set_background_eraser_options(current_background_eraser_options_);
  session->canvas->set_background_eraser_sampling(current_background_eraser_sampling_);
  session->canvas->set_magic_eraser_options(current_magic_eraser_options_);
  session->canvas->set_eyedropper_sample_size(current_eyedropper_sample_size_);
  session->canvas->set_eyedropper_sample_layers(current_eyedropper_sample_layers_);
  session->canvas->set_eyedropper_picks_background(current_eyedropper_picks_background_);
  session->canvas->set_eyedropper_show_sample_ring(current_eyedropper_show_sample_ring_);
  session->canvas->set_mixer_wet(current_mixer_wet_);
  session->canvas->set_mixer_load(current_mixer_load_);
  session->canvas->set_mixer_mix(current_mixer_mix_);
  session->canvas->set_mixer_flow(current_mixer_flow_);
  if (mixer_sample_all_layers_check_ != nullptr) {
    session->canvas->set_mixer_sample_all_layers(mixer_sample_all_layers_check_->isChecked());
  }
  session->canvas->set_brush_paint_mode(current_brush_paint_mode_);
  session->canvas->set_brush_smoothing(current_brush_smoothing_);
  session->canvas->set_brush_smoothing_pulled_string(current_brush_smoothing_pulled_string_);
  session->canvas->set_brush_smoothing_catch_up(current_brush_smoothing_catch_up_);
  session->canvas->set_brush_smoothing_catch_up_end(current_brush_smoothing_catch_up_end_);
  session->canvas->set_brush_smoothing_zoom_adjust(current_brush_smoothing_zoom_adjust_);
  apply_pattern_stamp_settings_to_canvas(session->canvas);
  apply_selection_modes_to_canvas(session->canvas);
  session->canvas->set_tool(current_tool_);
  session->canvas->set_marquee_style(current_marquee_style_);
  session->canvas->set_marquee_fixed_size(marquee_fixed_size_for_canvas().width(), marquee_fixed_size_for_canvas().height());
  session->canvas->set_marquee_corner_radius(current_marquee_corner_radius_);
  session->canvas->set_selection_feather_radius(current_selection_feather_radius_);
  session->canvas->set_selection_antialias(current_selection_antialias_);
  if (shape_pixel_options_ != nullptr) {
    shape_pixel_options_->apply_to_canvas(*session->canvas);
    session->canvas->set_shape_pixel_style(shape_pixel_style_for_canvas());
  }
  session->canvas->set_shape_corner_radius(current_shape_corner_radius_);
  session->canvas->set_vector_tool_mode(current_vector_tool_mode_);
  session->canvas->set_pen_auto_add_delete(current_pen_auto_add_delete_);
  // The tool's own settings: the fields may be showing a selected polygon's (GitHub #810).
  session->canvas->set_polygon_sides(canvas_ != nullptr ? canvas_->polygon_sides() : current_polygon_sides_);
  session->canvas->set_polygon_star_inset(canvas_ != nullptr ? canvas_->polygon_star_inset()
                                                             : current_polygon_star_inset_);
  session->canvas->set_polygon_corner_radius(current_polygon_corner_radius_);
  session->canvas->set_polygon_inner_radius(current_polygon_inner_radius_);
  session->canvas->set_polygon_left_curve(current_polygon_left_curve_);
  session->canvas->set_polygon_right_curve(current_polygon_right_curve_);
  if (custom_shape_combo_ != nullptr) {
    const auto shape_id = custom_shape_combo_->currentData().toString();
    const auto* shape_entry =
        shape_id.isEmpty() ? nullptr : custom_shape_library().find_entry_by_shape_id(shape_id);
    session->canvas->set_custom_shape_path(
        shape_entry != nullptr ? std::make_shared<const patchy::VectorPath>(shape_entry->path)
                               : std::shared_ptr<const patchy::VectorPath>{});
  }
  apply_canvas_aid_settings(session->canvas);

  auto* canvas = session->canvas;
  const auto tab_title = session->title;
  initialize_session_history(*session, initial_history_label.isEmpty()
                                                    ? tr("New document")
                                                    : std::move(initial_history_label));
  if (before_activation) {
    before_activation(*session);
  }
  // Hide the welcome panel before adding a visible canvas or pumping progress.
  // Tab insertion activates the first page synchronously; handle activation
  // once below so a large document does not rebuild every layer row twice.
  if (start_panel_ != nullptr) {
    start_panel_->hide();
  }
  // The bars and panels come back before the canvas is sized, so the document is fitted to
  // the view it really gets.
  set_home_screen_chrome_hidden(false);
  {
    const QSignalBlocker blocker(document_tabs_);
    const auto tab_index = document_tabs_->addTab(canvas, tab_title);
    set_document_tab_label(tab_index, *session);
    for (const auto side : {QTabBar::LeftSide, QTabBar::RightSide}) {
      if (auto* button = document_tabs_->tabBar()->tabButton(tab_index, side)) {
        bind_tooltip(button, QT_TR_NOOP("Close Tab"));
      }
    }
    if (!background) {
      document_tabs_->setCurrentIndex(tab_index);
    }
  }
  // Publish only after insertion: QStackedWidget may send FocusIn even with
  // tab signals blocked, and that must not activate a half-installed session.
  sessions_.add(std::move(session));
  if (background) {
    // The active document, its panels, and the current tab are untouched: selecting
    // the tab later runs activate_document_canvas, which does everything skipped here.
    refresh_document_tab_titles();
    canvas->hide_move_transform_box_until_layer_pick();
    return;
  }
  // Unreachable while the preview-dialog edit lock is held: every document
  // creation entry point (File > New/Open, open_document_path, drag & drop,
  // scanner import) refuses up front, so this tail may assume the new session
  // owns activation. configure_canvas still births canvases edit-locked as
  // defense in depth.
  //: Shown while decoding a file and while preparing its document session and layer rows.
  const auto opening_label = tr("Opening %1...").arg(tab_title);
  if (open_progress_ != nullptr) {
    // An open that already shows progress (a PDF import, docs/pdf-import.md "Progress")
    // keeps that one dialog through the layer rows instead of starting another.
    open_progress_->set_step(opening_label, 0, 0);
    activate_document_canvas(canvas, [this] {
      if (open_progress_ != nullptr) {
        open_progress_->pump_throttled();
      }
    });
  } else {
    QProgressDialog progress(opening_label, QString(), 0, 0, this);
    progress.setObjectName(QStringLiteral("openSessionProgressDialog"));
    set_progress_dialog_title(progress, tr("Opening %1"), tab_title);
    progress.setWindowModality(Qt::WindowModal);
    progress.setCancelButton(nullptr);
    progress.setAutoClose(false);
    progress.setAutoReset(false);
    const auto started = std::chrono::steady_clock::now();
    auto last_tick = started;
    const auto tick_progress = [&] {
      const auto now = std::chrono::steady_clock::now();
      if (now - last_tick < std::chrono::milliseconds(32)) {
        return;
      }
      if (!progress.isVisible() && now - started >= std::chrono::milliseconds(500)) {
        remember_dialog_position(progress);
        progress.show();
      }
      QApplication::processEvents(QEventLoop::ExcludeUserInputEvents, 16);
      // Budget row work between pumps, excluding time spent delivering events.
      // Otherwise a slow pump immediately schedules another one on the next row.
      last_tick = std::chrono::steady_clock::now();
    };
    activate_document_canvas(canvas, tick_progress);
  }
  if (used_default_tool_settings) {
    if (brush_preset_combo_ != nullptr) {
      const auto preset_index = brush_preset_combo_->findData(default_startup_brush_preset_id());
      if (preset_index >= 0) {
        brush_preset_combo_->setCurrentIndex(preset_index);
      }
    }
    sync_brush_controls_from_canvas();
  }
  refresh_document_tab_titles();
  if (startup_tool_settings_pending_) {
    // Startup opens with no document, so the one-time settings load waits for the
    // first canvas; the options bar then re-reads the stored values it applied.
    // The flag clears after the load: save_tool_settings is a no-op until then.
    load_tool_settings();
    sync_tool_option_controls_from_canvas();
    startup_tool_settings_pending_ = false;
    // The stored tool's own activation (eraser values, status hint, flyout face) runs
    // only now that a canvas exists; Brush is the palette's built-in default.
    if (current_tool_ != CanvasTool::Brush) {
      activate_tool(current_tool_);
    }
  }
  update_start_panel_visibility();
  // A new document shows no Move transform box until a layer is picked (GitHub issue 785,
  // docs/layer-panel-selection.md "After a document opens"). Last, after the tool and the
  // first selection reached the canvas: neither of those is the user picking anything.
  canvas->hide_move_transform_box_until_layer_pick();
}

void MainWindow::update_start_panel_visibility() {
  if (start_panel_ == nullptr || document_tabs_ == nullptr) {
    return;
  }
  const bool show = sessions_.empty();
  if (show) {
    refresh_recent_history();
    start_panel_->set_recent_files(recent_files_);
    start_panel_->set_open_files(open_file_paths());
    start_panel_->setGeometry(document_tabs_->rect());
    start_panel_->raise();
  }
  start_panel_->setVisible(show);
  apply_home_screen_minimum_size();
  sync_home_screen_chrome();
}

void MainWindow::apply_home_screen_minimum_size() {
  if (start_panel_ == nullptr || document_tabs_ == nullptr) {
    return;
  }
  // The Home Screen is a manual overlay, so its minimum does not reach the window by itself, and
  // with the bars and the column hidden nothing else holds the window open (Seth, November 29,
  // 2026: it could be dragged to a sliver). The tab area takes the panel's minimum while the
  // Home Screen shows and gets its own back when a document opens.
  if (sessions_.empty()) {
    if (!document_tabs_minimum_before_home_.has_value()) {
      document_tabs_minimum_before_home_ = document_tabs_->minimumSize();
    }
    const auto floor = start_panel_->minimumSizeHint().expandedTo(*document_tabs_minimum_before_home_);
    if (document_tabs_->minimumSize() != floor) {
      document_tabs_->setMinimumSize(floor);
    }
  } else if (document_tabs_minimum_before_home_.has_value()) {
    document_tabs_->setMinimumSize(*document_tabs_minimum_before_home_);
    document_tabs_minimum_before_home_.reset();
  }
}

void MainWindow::activate_document_tab(int index) {
  auto* canvas = index >= 0 && document_tabs_ != nullptr
                     ? dynamic_cast<CanvasWidget*>(document_tabs_->widget(index))
                     : nullptr;
  activate_document_canvas(canvas);
}

void MainWindow::activate_document_canvas(CanvasWidget* canvas, const std::function<void()>& progress) {
  if (preview_dialog_edit_locked() && canvas != preview_dialog_edit_lock_canvas_) {
    if (auto* locked_canvas = preview_dialog_edit_lock_canvas_.data(); locked_canvas != nullptr) {
      if (auto* locked_session = session_for_canvas(locked_canvas);
          locked_session != nullptr && locked_session->float_window != nullptr) {
        locked_session->float_window->raise();
        locked_session->float_window->activateWindow();
      } else if (const auto locked_index = document_tabs_ != nullptr ? document_tabs_->indexOf(locked_canvas) : -1;
                 locked_index >= 0) {
        QSignalBlocker blocker(document_tabs_);
        document_tabs_->setCurrentIndex(locked_index);
      }
    }
    show_preview_dialog_edit_lock_message();
    return;
  }
  if (canvas != canvas_) finish_pending_shape_appearance_edit();
  const auto canvas_changed = canvas != canvas_;
  if (canvas_changed) {
    if (canvas_ != nullptr) {
      canvas_->close_brush_panel();  // its rows edit the active document's brush
    }
    // A status message is about the document that was active when it showed ("Created
    // 800 x 600 document", "Canvas 640 x 480"): it does not stay under another document
    // (GitHub issue 817). Cleared first, so whatever this activation or its caller shows
    // next (the incoming tab's import note, "x.png is already open") is kept.
    if (zoom_status_bar_ != nullptr) {
      zoom_status_bar_->clearMessage();
    }
    // An import note shows once (GitHub issue 853): the outgoing tab's note, once it has
    // been in front of the user, does not come back when the tab is selected again.
    if (auto* outgoing = canvas_ != nullptr ? session_for_canvas(canvas_) : nullptr;
        outgoing != nullptr && outgoing->import_status_note_shown) {
      outgoing->import_status_note.clear();
      outgoing->import_status_note_shown = false;
    }
    // Animation-preview playback belongs to the outgoing document: stop it and restore
    // the captured visibility while that document is still the active one.
    if (animation_preview_window_ != nullptr && has_active_document()) {
      animation_preview_window_->stop_playback_for(&document());
    }
    // Settle any open inline text edit while the OUTGOING canvas is still active:
    // the commit rasterizes into session(), so it must run before canvas_ moves.
    // User-driven tab clicks already committed via the focus change, but
    // programmatic switches (File > Open, float/dock) reach here mid-edit.
    finish_active_text_editor();
    // Brush settings are application-wide: capture the outgoing canvas's live
    // values so the incoming canvas (whose copies may be stale) inherits them.
    stash_active_brush_settings();
    stash_active_colors();
    // Layer ids restart per document, so the active-document thumbnail cache
    // cannot survive a document switch: it is parked with its own session and the
    // incoming session's tiles come back (GitHub issue 853).
    if (const auto* outgoing = canvas_ != nullptr ? session_for_canvas(canvas_) : nullptr; outgoing != nullptr) {
      park_layer_thumbnail_cache(outgoing->session_id);
    }
    if (const auto* incoming = canvas != nullptr ? session_for_canvas(canvas) : nullptr; incoming != nullptr) {
      restore_layer_thumbnail_cache(incoming->session_id);
    } else {
      layer_thumbnail_cache_.clear();
    }
    channel_thumbnail_cache_.clear();
    path_thumbnail_cache_.clear();
    layer_path_thumbnail_cache_ = {};
    // Same restart rule: a dismissed Paths-panel layer row must not stay
    // hidden because the incoming document reuses the layer id, and the
    // layer-change memory must not mistake the switch for a layer change.
    path_row_hidden_for_layer_.reset();
    paths_panel_layer_recorded_ = false;
    paths_panel_last_active_layer_.reset();
  }
  if (canvas == nullptr || session_for_canvas(canvas) == nullptr) {
    canvas_ = nullptr;
    refresh_options_bar();
    refresh_layer_list();
    refresh_layer_controls();
    refresh_channel_panel();
    refresh_document_info();
    refresh_history_panel();
    refresh_color_buttons();
    if (quick_mask_action_ != nullptr) {
      const QSignalBlocker blocker(quick_mask_action_);
      quick_mask_action_->setChecked(false);
    }
    update_undo_redo_actions();
    update_document_action_state();
    refresh_document_window_title();
    refresh_document_tab_active_state();
    update_start_panel_visibility();
    if (canvas_changed) {
      sync_import_note_status();
    }
    return;
  }
  canvas_ = canvas;
  if (canvas_changed) {
    apply_active_colors_to_canvas();
    canvas_->set_fill_opacity(current_fill_opacity_);
    canvas_->set_fill_softness(current_fill_softness_);
    canvas_->set_fill_tolerance(current_fill_tolerance_);
    canvas_->set_fill_contiguous(current_fill_contiguous_);
    canvas_->set_zoom_scrubby(current_zoom_scrubby_);
    canvas_->set_zoom_tool_zooms_out(current_zoom_tool_zooms_out_);
    canvas_->set_quick_select_size(current_quick_select_size_);
    canvas_->set_selection_brush_size(current_selection_brush_size_);
    canvas_->set_selection_brush_hardness(current_selection_brush_hardness_);
    canvas_->set_selection_brush_opacity(current_selection_brush_opacity_);
    canvas_->set_quick_mask_selected_areas(quick_mask_options_.selected_areas);
    canvas_->set_quick_mask_overlay(quick_mask_options_.color, quick_mask_options_.opacity);
    canvas_->set_selection_brush_overlay(current_selection_brush_overlay_color_,
                                         current_selection_brush_overlay_opacity_);
    canvas_->set_quick_select_sample_all_layers(current_quick_select_sample_all_layers_);
    canvas_->set_quick_select_enhance_edge(current_quick_select_enhance_edge_);
    canvas_->set_object_select_sample_all_layers(current_object_select_sample_all_layers_);
    canvas_->set_transform_interpolation(current_transform_interpolation_);
    canvas_->set_vector_tool_mode(current_vector_tool_mode_);
    canvas_->set_pen_auto_add_delete(current_pen_auto_add_delete_);
    canvas_->set_polygon_sides(current_polygon_sides_);
    canvas_->set_polygon_star_inset(current_polygon_star_inset_);
    canvas_->set_polygon_corner_radius(current_polygon_corner_radius_);
    canvas_->set_polygon_inner_radius(current_polygon_inner_radius_);
    canvas_->set_polygon_left_curve(current_polygon_left_curve_);
    canvas_->set_polygon_right_curve(current_polygon_right_curve_);
    canvas_->set_custom_shape_keep_proportions(vector_shape_link_size_button_ != nullptr &&
                                               vector_shape_link_size_button_->isChecked());
  }
  pending_layer_thumbnail_refresh_ = false;
  apply_selection_modes_to_canvas(canvas_);
  canvas_->set_tool(current_tool_);
  canvas_->set_crop_keep_proportions(crop_size_link_active());
  canvas_->set_marquee_style(current_marquee_style_);
  canvas_->set_marquee_fixed_size(marquee_fixed_size_for_canvas().width(), marquee_fixed_size_for_canvas().height());
  canvas_->set_marquee_corner_radius(current_marquee_corner_radius_);
  canvas_->set_crop_overlay(static_cast<CanvasWidget::CropOverlay>(current_crop_overlay_),
                            current_crop_overlay_orientation_, current_crop_overlay_while_dragging_);
  canvas_->set_perspective_crop_show_grid(current_perspective_crop_show_grid_);
  canvas_->set_red_eye_pupil_size(current_red_eye_pupil_size_);
  canvas_->set_red_eye_darken_amount(current_red_eye_darken_amount_);
  canvas_->set_selection_feather_radius(current_selection_feather_radius_);
  canvas_->set_selection_antialias(current_selection_antialias_);
  if (shape_pixel_options_ != nullptr) {
    shape_pixel_options_->apply_to_canvas(*canvas_);
    canvas_->set_shape_pixel_style(shape_pixel_style_for_canvas());
  }
  canvas_->set_shape_corner_radius(current_shape_corner_radius_);
  canvas_->set_healing_diffusion(current_healing_diffusion_);
  canvas_->set_local_adjustment_strength(current_local_adjustment_strength_);
  canvas_->set_smudge_strength(current_smudge_strength_);
  canvas_->set_local_tone_range(current_local_tone_range_);
  canvas_->set_local_protect_tones(current_local_protect_tones_);
  canvas_->set_sponge_mode(current_sponge_mode_);
  canvas_->set_sponge_vibrance(current_sponge_vibrance_);
  canvas_->set_color_replace_options(current_color_replace_options_);
  canvas_->set_color_replace_sampling(current_color_replace_sampling_);
  canvas_->set_background_eraser_options(current_background_eraser_options_);
  canvas_->set_background_eraser_sampling(current_background_eraser_sampling_);
  canvas_->set_magic_eraser_options(current_magic_eraser_options_);
  canvas_->set_eyedropper_sample_size(current_eyedropper_sample_size_);
  canvas_->set_eyedropper_sample_layers(current_eyedropper_sample_layers_);
  canvas_->set_eyedropper_picks_background(current_eyedropper_picks_background_);
  canvas_->set_eyedropper_show_sample_ring(current_eyedropper_show_sample_ring_);
  canvas_->set_mixer_wet(current_mixer_wet_);
  canvas_->set_mixer_load(current_mixer_load_);
  canvas_->set_mixer_mix(current_mixer_mix_);
  canvas_->set_mixer_flow(current_mixer_flow_);
  if (mixer_sample_all_layers_check_ != nullptr) {
    canvas_->set_mixer_sample_all_layers(mixer_sample_all_layers_check_->isChecked());
  }
  canvas_->set_brush_paint_mode(current_brush_paint_mode_);
  canvas_->set_brush_smoothing(current_brush_smoothing_);
  canvas_->set_brush_smoothing_pulled_string(current_brush_smoothing_pulled_string_);
  canvas_->set_brush_smoothing_catch_up(current_brush_smoothing_catch_up_);
  canvas_->set_brush_smoothing_catch_up_end(current_brush_smoothing_catch_up_end_);
  canvas_->set_brush_smoothing_zoom_adjust(current_brush_smoothing_zoom_adjust_);
  apply_pattern_stamp_settings_to_canvas(canvas_);
  if (canvas_changed) {
    apply_active_brush_settings_to_canvas();
    sync_brush_controls_from_canvas();
  }
  apply_canvas_aid_settings(canvas_);
  refresh_vector_preview_action();
  canvas_->setFocus(Qt::OtherFocusReason);
  refresh_options_bar();
  {
    // Row construction can yield to paints/timers during session setup. Keep
    // the document and active tab fixed until all row references are retired.
    std::optional<PreviewDialogEditLock> edit_lock;
    if (progress) {
      edit_lock.emplace(*this);
    }
    // A return to a document builds the widgets of the rows out of view after it shows
    // (issue 853). A document's first showing builds them all, as every other rebuild does.
    auto* incoming = session_for_canvas(canvas_);
    defer_offscreen_layer_rows_ = canvas_changed && incoming != nullptr && incoming->layer_rows_shown;
    const auto deferral = qScopeGuard([this] { defer_offscreen_layer_rows_ = false; });
    refresh_layer_list(false, progress);
    if (incoming != nullptr) {
      incoming->layer_rows_shown = true;
    }
  }
  refresh_layer_controls();
  refresh_channel_panel();
  refresh_document_info();
  sync_rotate_view_angle_spin();
  sync_view_flip_action();
  refresh_history_panel();
  refresh_color_buttons();
  if (quick_mask_action_ != nullptr) {
    const QSignalBlocker blocker(quick_mask_action_);
    quick_mask_action_->setChecked(canvas_->quick_mask_active());
  }
  if (tiling_mode_action_ != nullptr) {
    // Per-canvas state; the handler is on triggered, so this sync cannot re-apply it.
    tiling_mode_action_->setChecked(canvas_->tiling_preview_enabled());
  }
  if (view_extras_action_ != nullptr) {
    // Per-canvas state, like Seamless Tiling; the handler is on triggered.
    view_extras_action_->setChecked(canvas_->extras_visible());
  }
  canvas_->refresh_info_display();
  update_undo_redo_actions();
  update_document_action_state();
  refresh_document_window_title();
  refresh_document_tab_active_state();
  if (canvas_changed) {
    // An import note follows its tab (GitHub issue 781): the incoming document's note
    // shows, and the outgoing one's does not stay under a document it is not about.
    sync_import_note_status();
  }
  if (auto* activated = session_for_canvas(canvas_); activated != nullptr && activated->fit_view_on_first_activation) {
    // A session added in the background has never been shown. Fit now, and once more
    // after the event loop has given the newly shown page its real geometry (the
    // stacked layout sizes a page when it becomes current, which can be a posted
    // layout request rather than this call stack).
    activated->fit_view_on_first_activation = false;
    canvas_->fit_to_view_without_enlarging();
    const auto session_id = activated->session_id;
    QTimer::singleShot(0, this, [this, session_id] {
      if (auto* settled = session_with_id(session_id); settled != nullptr && settled->canvas == canvas_) {
        canvas_->fit_to_view_without_enlarging();
      }
    });
  }
}

void MainWindow::refresh_document_tab_active_state() {
  if (document_tabs_ == nullptr) {
    return;
  }
  auto* tab_bar = document_tabs_->tabBar();
  if (tab_bar == nullptr) {
    return;
  }
  // A QTabWidget always has a current tab; it only deserves the selected look
  // while its document is the active one. With a float window active (or no
  // document at all) the tab strip has no active document to show.
  const bool inactive = document_tabs_->count() > 0 && document_tabs_->currentWidget() != canvas_;
  if (tab_bar->property("documentTabsInactive").toBool() == inactive) {
    return;
  }
  tab_bar->setProperty("documentTabsInactive", inactive);
  tab_bar->style()->unpolish(tab_bar);
  tab_bar->style()->polish(tab_bar);
  tab_bar->update();
}

bool MainWindow::close_document_tab(int index) {
  if (document_tabs_ == nullptr || index < 0 || index >= document_tabs_->count()) {
    return false;
  }
  auto* target_session = session_for_canvas(dynamic_cast<CanvasWidget*>(document_tabs_->widget(index)));
  return target_session != nullptr && close_document_session(*target_session);
}

bool MainWindow::close_active_document() {
  auto* target_session = active_session();
  return target_session != nullptr && close_document_session(*target_session);
}

bool MainWindow::close_document_session(DocumentSession& target_session, CloseConfirmation confirmation) {
  if (preview_dialog_edit_locked()) {
    show_preview_dialog_edit_lock_message();
    return false;
  }
  // Everything below re-resolves the session by id: the text-editor commit and the
  // smart-object child recursion both run arbitrary UI code (dialogs, nested
  // closes) that can erase sessions_ entries.
  const auto target_id = target_session.session_id;
  if (&target_session == active_session()) finish_pending_shape_appearance_edit();
  // Commit any in-progress inline text edit while its canvas is still active:
  // the pending text belongs in the save-changes decision below, and an editor
  // that survives into removeTab() auto-commits on the focus change mid
  // teardown, after activation has already moved canvas_.
  finish_active_text_editor();
  auto* live_session = session_with_id(target_id);
  if (live_session == nullptr) {
    return false;
  }
  // Stop animation-preview playback before this session's document can be destroyed, and
  // before the save-changes prompt below, so a Save writes the real layer visibility and
  // not the frame the preview happened to be showing.
  if (animation_preview_window_ != nullptr) {
    animation_preview_window_->stop_playback_for(&live_session->document);
  }
  // Closing a document whose Edit Smart Object Contents tabs are still open would
  // orphan their commit target, so resolve the children first (each modified child
  // gets its own save prompt; Save commits into this still-open parent). Children
  // are held as ids, not pointers: closing one child can recursively close another
  // (nested smart objects), and a stale pointer must never be revisited.
  if (const auto children = open_smart_object_child_sessions(target_id); !children.empty()) {
    std::vector<std::int64_t> child_ids;
    child_ids.reserve(children.size());
    for (const auto* child : children) {
      child_ids.push_back(child->session_id);
    }
    // A quit is already closing everything; its loop asked about modified children
    // first (they come after their parent), so the ones left close without a question.
    if (confirmation == CloseConfirmation::Ask) {
      const auto title = live_session->title.isEmpty() ? tr("Untitled") : live_session->title;
      const auto answer = show_warning_message(
          this, tr("Close smart object contents?"),
          tr("%1 has smart object contents open for editing. Close those tabs too?").arg(title),
          QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Yes,
          QStringLiteral("closeSmartObjectChildrenMessageBox"));
      if (answer != QMessageBox::Yes) {
        return false;
      }
    }
    for (const auto child_id : child_ids) {
      if (auto* child = session_with_id(child_id); child != nullptr && !close_document_session(*child)) {
        return false;
      }
    }
    auto* refreshed = session_with_id(target_id);
    return refreshed != nullptr && close_document_session(*refreshed, confirmation);
  }
  if (confirmation == CloseConfirmation::Ask && !confirm_close_session(*live_session)) {
    return false;
  }
  // The Home Screen grid's picture of this file, taken while the canvas still exists: for an
  // open whose first render came after add_recent_file's tries, or a file opened before the
  // grid was turned on. A document with discarded edits is skipped there (it no longer shows
  // what the file holds). A negative attempt asks for this one try only: the canvas is going
  // away.
  if (!live_session->path.isEmpty()) {
    capture_recent_thumbnail(live_session->path, -1);
  }
#ifndef Q_OS_WASM
  // The session is going away with the user's consent: its recovery copy has no
  // purpose any more (a copy that outlived the session would be "recovered" as a
  // phantom document after a later crash).
  discard_recovery_for_session(target_id);
#endif
  // Edit in Default App copies of this document's smart objects have nowhere to go now.
  stop_external_smart_object_edits_for_session(target_id);
  auto* canvas = live_session->canvas;
  auto* float_window = live_session->float_window;
  live_session->float_window = nullptr;
  if (float_window == nullptr && document_tabs_ != nullptr) {
    if (const auto tab_index = document_tabs_->indexOf(canvas); tab_index >= 0) {
      // Blocked so removeTab's currentChanged cannot activate the neighbor while
      // the dying session is still in sessions_; the fallback activation below is
      // the close's single activation.
      const QSignalBlocker blocker(document_tabs_);
      document_tabs_->removeTab(tab_index);
    }
  }
  if (canvas_ == canvas) {
    // Brush settings are application-wide; capture the closing canvas's live
    // values while it is still canvas_ (the blocked removeTab means no
    // activation ran to stash them), then drop the pointer before the delete so
    // the fallback activation below starts from a clean slate.
    stash_active_brush_settings();
    stash_active_colors();
    canvas_ = nullptr;
  }
  if (float_window != nullptr) {
    // The window may be inside its own closeEvent right now: detach the canvas,
    // then release the window asynchronously (never a synchronous delete).
    (void)float_window->take_canvas();
    float_window->hide();
    float_window->deleteLater();
  }
  // Destroy the canvas BEFORE erasing the session: take_canvas's reparent and
  // the delete both deliver hide/focus-out events synchronously, and those
  // handlers (stroke commits, quick-mask finish, magnetic-lasso cancel) walk
  // canvas->document_, which is owned by the session. Erasing first left a
  // narrow use-after-free window on the freed Document.
  delete canvas;
  // Re-resolve after the teardown events above: they run arbitrary handlers. The
  // removed entry dies at the end of this statement, as the erase did.
  cancel_open_watermark_check(target_id);
  parked_layer_thumbnail_caches_.erase(target_id);
  (void)sessions_.remove(*live_session);
  if (canvas_ == nullptr) {
    // activate_document_session (not _canvas) so a floated successor's window is
    // also raised: the main window would otherwise show an empty tab area while
    // the newly active document sits buried or minimized.
    if (auto* fallback = session_for_canvas(fallback_active_canvas()); fallback != nullptr) {
      activate_document_session(*fallback);
    } else {
      activate_document_canvas(nullptr);
    }
  } else {
    // A background document closed; the active one keeps activation and only
    // re-runs its (idempotent) activation to refresh panel/action state.
    activate_document_canvas(canvas_);
  }
  refresh_document_tab_titles();
  if (sessions_.empty() && statusBar() != nullptr) {
    statusBar()->showMessage(tr("No document"));
  }
  fire_theme_event(ThemeSoundEvent::DocumentClosed);
  return true;
}

void MainWindow::close_other_document_tabs(int index) {
  if (document_tabs_ == nullptr || index < 0 || index >= document_tabs_->count()) {
    return;
  }
  if (const auto* keep_session = session_for_canvas(dynamic_cast<CanvasWidget*>(document_tabs_->widget(index)));
      keep_session != nullptr) {
    close_other_document_sessions(keep_session->session_id);
  }
}

void MainWindow::close_other_document_sessions(std::int64_t keep_id) {
  if (preview_dialog_edit_locked()) {
    show_preview_dialog_edit_lock_message();
    return;
  }
  if (session_with_id(keep_id) == nullptr) {
    return;
  }
  // Sessions, not tab indexes: "others" includes documents floated into their own
  // windows, and the one kept may be floated too. Ids are snapshotted first because
  // closing mutates sessions_.
  auto other_ids = sessions_.ids();
  std::erase(other_ids, keep_id);
  const CloseBatchScope batch(*this, other_ids);
  for (auto other_it = other_ids.rbegin(); other_it != other_ids.rend(); ++other_it) {
    auto* candidate = session_with_id(*other_it);
    if (candidate != nullptr && !close_document_session(*candidate)) {
      break;
    }
  }
  if (auto* keep = session_with_id(keep_id); keep != nullptr) {
    activate_document_session(*keep);
  }
}

void MainWindow::close_all_document_tabs() {
  if (preview_dialog_edit_locked()) {
    show_preview_dialog_edit_lock_message();
    return;
  }
  const auto session_ids = sessions_.ids();
  const CloseBatchScope batch(*this, session_ids);
  for (auto id_it = session_ids.rbegin(); id_it != session_ids.rend(); ++id_it) {
    auto* candidate = session_with_id(*id_it);
    if (candidate != nullptr && !close_document_session(*candidate)) {
      break;
    }
  }
}

void MainWindow::float_document_session(DocumentSession& target_session) {
#ifdef Q_OS_WASM
  // A browser tab is one window: Qt for WebAssembly has no window manager and
  // no system move, so a "floated" document covers the whole canvas and buries
  // the rest of the UI with no way to drag it off. Every float entry point
  // (Window menu, hotkey, tab context menu, tab tear-off, Float All) funnels
  // through here, so this single guard turns the feature off on wasm.
  return;
#endif
  if (preview_dialog_edit_locked()) {
    show_preview_dialog_edit_lock_message();
    return;
  }
  if (target_session.float_window != nullptr) {
    activate_document_session(target_session);
    return;
  }
  auto* canvas = target_session.canvas;
  if (canvas == nullptr || document_tabs_ == nullptr) {
    return;
  }
  // A live inline text edit commits into the ACTIVE session; settle it before
  // its editor's canvas is reparented out from under it.
  if (canvas == canvas_) {
    finish_active_text_editor();
  }
  const auto source_size = canvas->size();
  target_session.floated_from_tab_index = document_tabs_->indexOf(canvas);
  if (target_session.floated_from_tab_index >= 0) {
    // Blocked: removeTab's currentChanged would activate the neighbor tab and
    // stash/apply tool state against it mid-float. The float window activation
    // below is the single activation this operation performs.
    const QSignalBlocker blocker(document_tabs_);
    document_tabs_->removeTab(target_session.floated_from_tab_index);
  }
  int existing_floats = 0;
  for (const auto& candidate : sessions_) {
    if (candidate->float_window != nullptr) {
      ++existing_floats;
    }
  }
  auto* float_window = new DocumentFloatWindow(*this, canvas);
  target_session.float_window = float_window;
  // Associating the registered actions with the float makes Qt's shortcut
  // context match while the float is the active window. Every register_hotkey
  // call happens during construction except the script commands, and
  // refresh_script_commands adds each new one to every existing float itself,
  // so this snapshot stays complete (docs/float-windows.md).
  for (const auto& command : hotkey_registry_.commands()) {
    if (command.action != nullptr) {
      float_window->addAction(command.action);
    }
  }
  auto float_size = source_size.expandedTo(QSize(320, 240));
  auto float_position =
      document_workspace_global().topLeft() + QPoint(24 + 32 * existing_floats, 24 + 32 * existing_floats);
  if (auto* target_screen = screen(); target_screen != nullptr) {
    const auto available = target_screen->availableGeometry();
    float_size = float_size.boundedTo(available.size() * 0.9);
    // std::max keeps clamp's lo <= hi even on degenerate screen geometry
    // (remote desktop, monitor hot-unplug), where lo > hi is undefined behavior.
    float_position.setX(std::clamp(float_position.x(), available.left(),
                                   std::max(available.left(), available.right() - float_size.width())));
    float_position.setY(std::clamp(float_position.y(), available.top(),
                                   std::max(available.top(), available.bottom() - float_size.height())));
  }
  float_window->resize(float_size);
  float_window->move(float_position);
  refresh_document_tab_titles();
  // Shows/raises the float and activates its canvas directly: offscreen and
  // headless platforms may never deliver the WindowActivate event.
  activate_document_session(target_session);
}

void MainWindow::tear_off_document_tab(int index, QPoint global_position) {
  if (document_tabs_ == nullptr) {
    return;
  }
  auto* target_session = session_for_canvas(dynamic_cast<CanvasWidget*>(document_tabs_->widget(index)));
  if (target_session == nullptr) {
    return;
  }
  if (auto* tab_bar = document_tabs_->tabBar(); tab_bar != nullptr) {
    // End QTabBar's internal move-drag cleanly before its tab disappears.
    QMouseEvent release(QEvent::MouseButtonRelease, tab_bar->mapFromGlobal(global_position),
                        global_position, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(tab_bar, &release);
  }
  float_document_session(*target_session);
  auto* float_window = target_session->float_window;
  if (float_window == nullptr) {
    return;  // refused (preview-dialog edit lock)
  }
  // Title bar under the cursor, then let the OS continue the drag in the same
  // motion. startSystemMove is a no-op on platforms without it (offscreen);
  // the window then simply stays where it was placed.
  float_window->move(global_position - QPoint(float_window->width() / 4, 12));
  if (auto* handle = float_window->windowHandle(); handle != nullptr) {
    handle->startSystemMove();
  }
}

void MainWindow::dock_document_session(DocumentSession& target_session) {
  if (preview_dialog_edit_locked()) {
    show_preview_dialog_edit_lock_message();
    return;
  }
  auto* float_window = target_session.float_window;
  if (float_window == nullptr || document_tabs_ == nullptr) {
    return;
  }
  if (target_session.canvas == canvas_) {
    finish_active_text_editor();
  }
  auto* canvas = float_window->take_canvas();
  target_session.float_window = nullptr;
  float_window->hide();
  float_window->deleteLater();
  const auto tab_index = std::clamp(target_session.floated_from_tab_index, 0, document_tabs_->count());
  target_session.floated_from_tab_index = -1;
  const auto was_active = canvas == canvas_;
  {
    // Blocked for the same reason as float_document_session: inserting must not
    // route activation through whichever tab happens to become current.
    const QSignalBlocker blocker(document_tabs_);
    const auto inserted_index = document_tabs_->insertTab(tab_index, canvas, session_display_title(target_session));
    set_document_tab_label(inserted_index, target_session);
    if (was_active) {
      document_tabs_->setCurrentIndex(tab_index);
    }
  }
  if (was_active) {
    activate_document_canvas(canvas);
  }
  refresh_document_tab_titles();
  update_document_action_state();
}

void MainWindow::float_active_document() {
  if (auto* target_session = active_session(); target_session != nullptr) {
    float_document_session(*target_session);
  }
}

void MainWindow::dock_active_document() {
  if (auto* target_session = active_session(); target_session != nullptr) {
    dock_document_session(*target_session);
  }
}

void MainWindow::consolidate_all_to_tabs() {
  if (preview_dialog_edit_locked()) {
    show_preview_dialog_edit_lock_message();
    return;
  }
  auto* active_canvas = canvas_;
  for (const auto& target_session : sessions_) {
    if (target_session->float_window != nullptr) {
      dock_document_session(*target_session);
    }
  }
  if (auto* active_session = session_for_canvas(active_canvas); active_session != nullptr) {
    activate_document_session(*active_session);
  }
}

void MainWindow::float_all_documents() {
  if (preview_dialog_edit_locked()) {
    show_preview_dialog_edit_lock_message();
    return;
  }
  auto* active_canvas = canvas_;
  for (const auto& target_session : sessions_) {
    if (target_session->float_window == nullptr) {
      float_document_session(*target_session);
    }
  }
  if (auto* target_session = session_for_canvas(active_canvas); target_session != nullptr) {
    activate_document_session(*target_session);
  }
}

namespace {

// Places a top-level window so its FRAME fills `cell` (setGeometry positions the
// client area; without the frame compensation, tiled windows overlap by their
// title-bar and border widths). Offscreen platforms report no frame, so the
// adjustment degrades to setGeometry(cell).
void set_frame_geometry(QWidget& window, const QRect& cell) {
  const auto frame = window.frameGeometry();
  const auto client = window.geometry();
  const QPoint top_left_delta = client.topLeft() - frame.topLeft();
  const QSize frame_extra(frame.width() - client.width(), frame.height() - client.height());
  window.setGeometry(QRect(cell.topLeft() + top_left_delta,
                           QSize(std::max(120, cell.width() - frame_extra.width()),
                                 std::max(90, cell.height() - frame_extra.height()))));
}

}  // namespace

QRect MainWindow::document_workspace_global() const {
  if (document_tabs_ != nullptr && !isMinimized()) {
    const QRect workspace(document_tabs_->mapToGlobal(QPoint(0, 0)), document_tabs_->size());
    if (workspace.width() >= 200 && workspace.height() >= 150) {
      return workspace;
    }
  }
  return screen() != nullptr ? screen()->availableGeometry() : QRect(0, 0, 1280, 800);
}

void MainWindow::tile_float_windows() {
  if (preview_dialog_edit_locked()) {
    show_preview_dialog_edit_lock_message();
    return;
  }
  if (sessions_.empty()) {
    return;
  }
  if (isMinimized()) {
    // Arranging documents around an invisible workspace is meaningless; restore
    // first so the workspace rect below is real.
    showNormal();
  }
  float_all_documents();
  std::vector<DocumentFloatWindow*> floats;
  floats.reserve(sessions_.size());
  for (const auto& target_session : sessions_) {
    if (target_session->float_window != nullptr) {
      floats.push_back(target_session->float_window);
    }
  }
  if (floats.empty()) {
    return;
  }
  const auto available = document_workspace_global();
  const auto count = static_cast<int>(floats.size());
  const auto columns = static_cast<int>(std::ceil(std::sqrt(static_cast<double>(count))));
  const auto rows = (count + columns - 1) / columns;
  const auto cell_width = available.width() / columns;
  const auto cell_height = available.height() / rows;
  for (int index = 0; index < count; ++index) {
    const auto column = index % columns;
    const auto row = index / columns;
    const QRect cell(available.left() + column * cell_width, available.top() + row * cell_height, cell_width,
                     cell_height);
    set_frame_geometry(*floats[static_cast<std::size_t>(index)], cell);
    floats[static_cast<std::size_t>(index)]->raise();
  }
  // Keep the active document's window on top of the arrangement.
  if (auto* target_session = active_session(); target_session != nullptr) {
    activate_document_session(*target_session);
  }
}

void MainWindow::cascade_float_windows() {
  if (preview_dialog_edit_locked()) {
    show_preview_dialog_edit_lock_message();
    return;
  }
  if (sessions_.empty()) {
    return;
  }
  if (isMinimized()) {
    showNormal();
  }
  float_all_documents();
  const auto available = document_workspace_global();
  const QSize window_size(available.width() * 3 / 5, available.height() * 3 / 5);
  constexpr int kCascadeStep = 36;
  int step = 0;
  for (const auto& target_session : sessions_) {
    auto* float_window = target_session->float_window;
    if (float_window == nullptr) {
      continue;
    }
    auto position = available.topLeft() + QPoint(kCascadeStep * step, kCascadeStep * step);
    // Wrap back to the origin once the stagger would push the window off screen.
    if (position.x() + window_size.width() > available.right() ||
        position.y() + window_size.height() > available.bottom()) {
      step = 0;
      position = available.topLeft();
    }
    set_frame_geometry(*float_window, QRect(position, window_size));
    float_window->raise();
    ++step;
  }
  if (auto* target_session = active_session(); target_session != nullptr) {
    activate_document_session(*target_session);
  }
}

bool MainWindow::handle_float_window_close_request(DocumentFloatWindow* window) {
  auto* target_session = session_for_float_window(window);
  if (target_session == nullptr) {
    return true;
  }
  return close_document_session(*target_session);
}

void MainWindow::handle_float_window_activated(DocumentFloatWindow* window) {
  if (shutting_down_) {
    return;
  }
  auto* target_session = session_for_float_window(window);
  if (target_session == nullptr || target_session->canvas == nullptr) {
    return;
  }
  if (target_session->canvas != canvas_) {
    activate_document_canvas(target_session->canvas);
  }
  if (target_session->canvas == canvas_) {
    // Windows resets the cursor on window re-activation; same fix as the main
    // window's ActivationChange handling.
    target_session->canvas->refresh_tool_cursor();
  }
}

void MainWindow::handle_float_window_drag_moved(DocumentFloatWindow* window) {
  if (shutting_down_ || window == nullptr || !window->isVisible() || preview_dialog_edit_locked()) {
    set_float_dock_highlight_visible(false);
    return;
  }
  // Only a USER drag holds the left button through the move; programmatic moves
  // (creation cascade, Tile/Cascade) never arm the dock check.
  if ((QGuiApplication::mouseButtons() & Qt::LeftButton) == 0) {
    set_float_dock_highlight_visible(false);
    return;
  }
  auto* target_session = session_for_float_window(window);
  if (target_session == nullptr) {
    set_float_dock_highlight_visible(false);
    return;
  }
  float_dock_candidate_session_id_ = target_session->session_id;
  if (float_dock_check_timer_ == nullptr) {
    float_dock_check_timer_ = new QTimer(this);
    float_dock_check_timer_->setSingleShot(true);
    float_dock_check_timer_->setInterval(150);
    connect(float_dock_check_timer_, &QTimer::timeout, this, [this] {
      auto* candidate = session_with_id(float_dock_candidate_session_id_);
      if (candidate == nullptr || candidate->float_window == nullptr) {
        set_float_dock_highlight_visible(false);
        return;
      }
      if ((QGuiApplication::mouseButtons() & Qt::LeftButton) != 0) {
        // Still dragging (holding still); keep the affordance as the last move
        // left it and check again once the stream of moveEvents stops.
        float_dock_check_timer_->start();
        return;
      }
      set_float_dock_highlight_visible(false);
      maybe_dock_float_at(candidate->float_window, QCursor::pos());
    });
  }
  float_dock_check_timer_->start();
  // Live affordance: the tab strip lights while releasing here would dock.
  update_float_dock_highlight(QCursor::pos());
}

void MainWindow::update_float_dock_highlight(QPoint global_position) {
  set_float_dock_highlight_visible(float_dock_zone_global().contains(global_position));
}

void MainWindow::set_float_dock_highlight_visible(bool visible) {
  if (!visible) {
    hide_tab_strip_highlight();
    return;
  }
  if (document_tabs_ == nullptr) {
    return;
  }
  const auto zone = float_dock_zone_global();
  show_tab_strip_highlight(QRect(document_tabs_->mapFromGlobal(zone.topLeft()), zone.size()));
}

void MainWindow::hide_tab_strip_highlight() {
  if (float_dock_highlight_ != nullptr) {
    float_dock_highlight_->hide();
  }
}

void MainWindow::show_tab_strip_highlight(QRect geometry) {
  if (document_tabs_ == nullptr) {
    return;
  }
  if (float_dock_highlight_ == nullptr) {
    float_dock_highlight_ = new QWidget(document_tabs_);
    float_dock_highlight_->setObjectName(QStringLiteral("floatDockHighlight"));
    // Purely a visual affordance: it must never intercept the pointer.
    float_dock_highlight_->setAttribute(Qt::WA_TransparentForMouseEvents);
  }
  // Rebuilt on every show, not once at construction: the accent moves with the
  // color scheme, and a sheet built inside the creation branch above would keep
  // the scheme that happened to be active the first time a document was floated.
  const auto accent = theme().accent_control;
  float_dock_highlight_->setStyleSheet(
      QStringLiteral("#floatDockHighlight { background: rgba(%1, %2, %3, 70); border: 2px solid rgb(%1, %2, %3); }")
          .arg(accent.red())
          .arg(accent.green())
          .arg(accent.blue()));
  float_dock_highlight_->setGeometry(geometry);
  float_dock_highlight_->raise();
  float_dock_highlight_->show();
}

QRect MainWindow::float_dock_zone_global() const {
  if (document_tabs_ == nullptr) {
    return QRect();
  }
  if (auto* tab_bar = document_tabs_->tabBar(); tab_bar != nullptr && tab_bar->count() > 0) {
    const auto top_left = tab_bar->mapToGlobal(QPoint(0, 0));
    // Full tab-widget width: a drop right of the last tab should still dock.
    return QRect(document_tabs_->mapToGlobal(QPoint(0, 0)).x(), top_left.y() - 8, document_tabs_->width(),
                 tab_bar->height() + 16);
  }
  // No tabs left (everything floated): the tab widget's top strip is the target.
  return QRect(document_tabs_->mapToGlobal(QPoint(0, 0)), QSize(document_tabs_->width(), 48));
}

void MainWindow::maybe_dock_float_at(DocumentFloatWindow* window, QPoint global_position) {
  if (preview_dialog_edit_locked()) {
    return;
  }
  if (!float_dock_zone_global().contains(global_position)) {
    return;
  }
  if (auto* target_session = session_for_float_window(window); target_session != nullptr) {
    dock_document_session(*target_session);
  }
}

MainWindow::DocumentSession* MainWindow::session_for_float_window(DocumentFloatWindow* window) noexcept {
  if (window == nullptr) {
    return nullptr;
  }
  for (const auto& candidate : sessions_) {
    if (candidate->float_window == window) {
      return candidate.get();
    }
  }
  return nullptr;
}

CanvasWidget* MainWindow::fallback_active_canvas() noexcept {
  if (document_tabs_ != nullptr) {
    if (auto* canvas = dynamic_cast<CanvasWidget*>(document_tabs_->currentWidget()); canvas != nullptr) {
      return canvas;
    }
  }
  for (auto candidate = sessions_.rbegin(); candidate != sessions_.rend(); ++candidate) {
    if ((*candidate)->float_window != nullptr && (*candidate)->canvas != nullptr) {
      return (*candidate)->canvas;
    }
  }
  return nullptr;
}

bool MainWindow::any_document_floated() const noexcept {
  return std::any_of(sessions_.begin(), sessions_.end(),
                     [](const auto& candidate) { return candidate->float_window != nullptr; });
}

void MainWindow::duplicate_document_session(std::int64_t session_id) {
  auto* source = session_with_id(session_id);
  if (source == nullptr) {
    return;
  }
  if (preview_dialog_edit_locked()) {
    // add_document_session's activation tail must never run under the lock.
    show_preview_dialog_edit_lock_message();
    return;
  }
  // The copy is the document as its tab shows it: settle what is still pending in it.
  // Text, opacity and blend edits in flight belong to the active document only; a
  // document left for another tab committed its text edit on the way out.
  if (source == active_session()) {
    finish_active_text_editor();
    cancel_layer_blend_preview();
    finish_pending_shape_appearance_edit();
    finish_pending_layer_opacity_edit();
    finish_pending_layer_fill_opacity_edit();
    finish_pending_layer_blend_edit();
  }
  if (source->canvas != nullptr) {
    source->canvas->commit_pending_pixel_shape();
    source->canvas->finish_free_transform();
  }
  source = session_with_id(session_id);
  if (source == nullptr) {
    return;
  }
  const auto source_title = source->title.isEmpty() ? tr("Untitled") : source->title;
  auto title = duplicate_document_title(*source);
  const auto selection = source->canvas != nullptr ? std::optional(source->canvas->capture_selection_snapshot())
                                                   : std::nullopt;
  const bool cmyk_proof = source->cmyk_proof;
  const auto source_tab = document_tabs_ != nullptr ? document_tabs_->indexOf(source->canvas) : -1;
  // Every copy below is by value. Documents, history states and stroke patches hold their
  // pixels copy-on-write, so the two documents share memory until one of them paints, and
  // an edit, undo or redo in one never reaches the other.
  const auto hand_over = [source](DocumentSession& copy) {
    copy.history = source->history;
    // A held nudge or a selection move in the source is not a run in the copy.
    copy.history.set_edit_run_token(0);
    copy.history.set_selection_move_coalescing(false);
    // The history states carry the revisions they restore, so the copy counts on from the
    // source's. No state of it was ever saved: -1 is a revision no document reaches, so
    // the copy stays modified however far it is undone.
    copy.revision = source->revision;
    copy.next_revision = source->next_revision;
    copy.saved_revision = -1;
    copy.collapsed_layer_groups = source->collapsed_layer_groups;
    copy.expanded_layer_effects = source->expanded_layer_effects;
    copy.collapsed_smart_filters = source->collapsed_smart_filters;
    copy.visibility_isolation = source->visibility_isolation;
    copy.perspective_planes = source->perspective_planes;
  };
  const auto first_new_id = next_session_id_;
  add_document_session(Document(std::as_const(source->document)), title, QString(), QString(),
                       SessionActivation::Activate, hand_over);
  auto* copy = session_with_id(first_new_id);
  if (copy == nullptr || copy != active_session()) {
    return;
  }
  if (cmyk_proof) {
    (void)set_session_cmyk_proof(*copy, true);
  }
  if (selection.has_value() && canvas_ != nullptr) {
    canvas_->apply_selection_snapshot(*selection);
  }
  // Beside its original rather than after the last tab.
  if (source_tab >= 0 && document_tabs_ != nullptr) {
    if (const auto new_tab = document_tabs_->indexOf(copy->canvas); new_tab >= 0 && new_tab != source_tab + 1) {
      document_tabs_->tabBar()->moveTab(new_tab, std::min(source_tab + 1, document_tabs_->count() - 1));
    }
  }
  apply_opening_view(*copy);
  enforce_history_memory_budget(*copy);
  refresh_history_panel();
  update_undo_redo_actions();
  refresh_document_tab_titles();
  refresh_document_info();
  statusBar()->showMessage(tr("Duplicated %1 as %2").arg(source_title, title), kBriefStatusMessageMs);
}

void MainWindow::show_document_tab_context_menu(const QPoint& position) {
  if (document_tabs_ == nullptr) {
    return;
  }
  auto* tab_bar = document_tabs_->findChild<QTabBar*>();
  if (tab_bar == nullptr) {
    return;
  }

  const auto tab_index = tab_bar->tabAt(position);
  if (tab_index < 0 || tab_index >= document_tabs_->count()) {
    return;
  }
  const auto* target_session = session_for_canvas(dynamic_cast<CanvasWidget*>(document_tabs_->widget(tab_index)));
  if (target_session == nullptr) {
    return;
  }

  QMenu menu(tab_bar);
  menu.setObjectName(QStringLiteral("documentTabContextMenu"));
  populate_document_context_menu(menu, target_session->session_id);
  menu.exec(tab_bar->mapToGlobal(position));
}

void MainWindow::show_float_window_context_menu(DocumentFloatWindow* window, QPoint global_position) {
  if (shutting_down_) {
    return;
  }
  auto* target_session = session_for_float_window(window);
  if (target_session == nullptr || target_session->canvas == nullptr) {
    return;
  }
  // Any click on a float makes its document the active one, the title bar's right-click
  // included (the system may not have activated the window for it yet).
  if (target_session->canvas != canvas_) {
    activate_document_canvas(target_session->canvas);
  }
  if (target_session->canvas != canvas_) {
    return;  // a preview dialog holds another document; activation said so
  }
  // Owned by the main window, not the float: Close on this menu releases the float.
  QMenu menu(this);
  menu.setObjectName(QStringLiteral("documentFloatContextMenu"));
  populate_document_context_menu(menu, target_session->session_id);
  menu.exec(global_position);
}

void MainWindow::populate_document_context_menu(QMenu& menu, std::int64_t session_id) {
  const auto* target_session = session_with_id(session_id);
  if (target_session == nullptr) {
    return;
  }
  // A floated document has no tab to float: its entry docks it instead.
  const bool floated = target_session->float_window != nullptr;
  auto* close_action = menu.addAction(tr("Close"));
  auto* close_others_action = menu.addAction(tr("Close Others"));
  auto* close_all_action = menu.addAction(tr("Close All"));
  auto* float_action = menu.addAction(floated ? tr("Dock to Tabs") : tr("Float in Window"));
  menu.addSeparator();
  // Both work on the clicked document as it is, saved or not (docs/document-tabs.md).
  auto* duplicate_action = menu.addAction(tr("Duplicate Document"));
  auto* copy_image_action = menu.addAction(tr("Copy Image to Clipboard"));
  menu.addSeparator();
  auto* reopen_action = menu.addAction(tr("Reopen Document"));
  // Revert (F12) left the File menu for this menu (GitHub issue 619): the window's action
  // for the clicked document, with its key shown.
  auto* revert_action = menu.addAction(tr("Revert"));
#if defined(Q_OS_WIN)
  auto* reveal_action = menu.addAction(tr("Reveal in Explorer"));
#elif defined(Q_OS_MACOS)
  auto* reveal_action = menu.addAction(tr("Reveal in Finder"));
#else
  auto* reveal_action = menu.addAction(tr("Show in File Manager"));
#endif
  auto* copy_path_action = menu.addAction(tr("Copy File Path"));
  auto* rename_file_action = menu.addAction(tr("Rename File..."));
  menu.addSeparator();
  // File > Scan for Watermarks for the clicked document (docs/document-tabs.md).
  auto* scan_watermarks_action = menu.addAction(tr("Scan for Watermarks..."));
  close_action->setObjectName(QStringLiteral("documentTabCloseAction"));
  close_others_action->setObjectName(QStringLiteral("documentTabCloseOthersAction"));
  close_all_action->setObjectName(QStringLiteral("documentTabCloseAllAction"));
  float_action->setObjectName(floated ? QStringLiteral("documentTabDockAction")
                                      : QStringLiteral("documentTabFloatAction"));
  duplicate_action->setObjectName(QStringLiteral("documentTabDuplicateAction"));
  copy_image_action->setObjectName(QStringLiteral("documentTabCopyImageAction"));
  // Shown only; the window's actions (Window > Arrange, Image > Duplicate Document, Edit >
  // Copy Image to Clipboard) own any key the user gave them.
  for (const auto& [menu_action, window_action_name] :
       {std::pair<QAction*, QString>{float_action, floated ? QStringLiteral("windowDockDocumentAction")
                                                            : QStringLiteral("windowFloatDocumentAction")},
        std::pair<QAction*, QString>{duplicate_action, QStringLiteral("imageDuplicateDocumentAction")},
        std::pair<QAction*, QString>{copy_image_action, QStringLiteral("editCopyImageToClipboardAction")}}) {
    if (const auto* window_action = findChild<QAction*>(window_action_name); window_action != nullptr) {
      menu_action->setShortcut(window_action->shortcut());
      menu_action->setShortcutContext(Qt::WidgetShortcut);
    }
  }
  reopen_action->setObjectName(QStringLiteral("documentTabReopenAction"));
  revert_action->setObjectName(QStringLiteral("documentTabRevertAction"));
  if (revert_action_ != nullptr) {
    revert_action->setShortcut(revert_action_->shortcut());  // shown only; the window's action owns the key
    revert_action->setShortcutContext(Qt::WidgetShortcut);
  }
  reveal_action->setObjectName(QStringLiteral("documentTabRevealAction"));
  copy_path_action->setObjectName(QStringLiteral("documentTabCopyPathAction"));
  rename_file_action->setObjectName(QStringLiteral("documentTabRenameFileAction"));
  scan_watermarks_action->setObjectName(QStringLiteral("documentTabScanForWatermarksAction"));
  if (const auto* file_scan = findChild<QAction*>(QStringLiteral("fileScanForWatermarksAction")); file_scan != nullptr) {
    scan_watermarks_action->setShortcut(file_scan->shortcut());  // shown only; the File action owns the key
    scan_watermarks_action->setShortcutContext(Qt::WidgetShortcut);
  }
  close_others_action->setEnabled(sessions_.size() > 1);
  // The file actions need a disk path; never-saved documents (and embedded
  // smart-object child tabs) have none.
  const auto document_path = target_session->path;
  const bool has_path = !document_path.isEmpty();
  // A preview dialog holds its document as it is: no new tab, no move between the tabs
  // and a window, and no pending transform settled under it.
  const bool unlocked = !preview_dialog_edit_locked();
  float_action->setEnabled(unlocked || !floated);  // Float answers with the lock's message, as it did
  duplicate_action->setEnabled(unlocked);
  copy_image_action->setEnabled(unlocked);
  reopen_action->setEnabled(has_path);
  revert_action->setEnabled(unlocked && session_can_revert(*target_session));
  reveal_action->setEnabled(has_path);
  copy_path_action->setEnabled(has_path);
  // A linked smart object's tab is the parent's link target: renaming it would break
  // the link, so it stays a job for the parent's Relink.
  rename_file_action->setEnabled(has_path && !target_session->smart_object_link.has_value());
#ifdef Q_OS_WASM
  // A rename would only move a file inside the page's in-memory file system.
  rename_file_action->setVisible(false);
#endif

  // Every entry finds its document by session id when it runs: the document may have
  // closed, floated or docked while the menu was open.
  connect(close_action, &QAction::triggered, this, [this, session_id] {
    if (auto* target = session_with_id(session_id); target != nullptr) {
      (void)close_document_session(*target);
    }
  });
  connect(close_others_action, &QAction::triggered, this,
          [this, session_id] { close_other_document_sessions(session_id); });
  connect(close_all_action, &QAction::triggered, this, [this] { close_all_document_tabs(); });
  if (floated) {
    connect(float_action, &QAction::triggered, this, [this, session_id] {
      // After the menu has closed: docking deletes the window the menu opened over.
      QTimer::singleShot(0, this, [this, session_id] {
        if (auto* target = session_with_id(session_id); target != nullptr) {
          dock_document_session(*target);
        }
      });
    });
  } else {
#ifdef Q_OS_WASM
    // Float windows are off on wasm (float_document_session): the entry stays and answers
    // with the desktop-only prompt, like Window > Arrange > Float in Window (docs/wasm.md).
    connect(float_action, &QAction::triggered, this,
            [this, name = strip_menu_ellipsis(clean_action_text(float_action))] {
              // After the menu has closed, so the prompt does not run inside its loop.
              QTimer::singleShot(0, this, [this, name] { show_desktop_only_feature_message(this, name); });
            });
#else
    connect(float_action, &QAction::triggered, this, [this, session_id] {
      if (auto* target = session_with_id(session_id); target != nullptr) {
        float_document_session(*target);
      }
    });
#endif
  }
  // After the menu has closed: the new tab's progress and a refusal box do not run inside
  // its loop.
  connect(duplicate_action, &QAction::triggered, this, [this, session_id] {
    QTimer::singleShot(0, this, [this, session_id] { duplicate_document_session(session_id); });
  });
  connect(copy_image_action, &QAction::triggered, this, [this, session_id] {
    QTimer::singleShot(0, this, [this, session_id] { copy_document_image_to_clipboard(session_id); });
  });
  connect(reopen_action, &QAction::triggered, this, [this, session_id] {
    if (auto* reopen_session = session_with_id(session_id); reopen_session != nullptr) {
      reopen_document_session(*reopen_session);
    }
  });
  connect(revert_action, &QAction::triggered, this, [this, session_id] {
    // After the menu has closed, so the question and the reload do not run inside its loop.
    QTimer::singleShot(0, this, [this, session_id] {
      if (auto* target = session_with_id(session_id); target != nullptr) {
        activate_document_session(*target);
        revert_active_document();
      }
    });
  });
  connect(reveal_action, &QAction::triggered, this, [this, document_path] {
    reveal_path_in_file_explorer(document_path, /*is_file=*/true);
  });
  connect(copy_path_action, &QAction::triggered, this, [this, document_path] {
    QApplication::clipboard()->setText(QDir::toNativeSeparators(document_path));
    statusBar()->showMessage(tr("File path copied"));
  });
  connect(rename_file_action, &QAction::triggered, this, [this, session_id] { rename_document_file(session_id); });
  connect(scan_watermarks_action, &QAction::triggered, this, [this, session_id] {
    // After the menu has closed, so File Info is not opened from inside the menu's loop.
    QTimer::singleShot(0, this, [this, session_id] {
      if (auto* target = session_with_id(session_id); target != nullptr) {
        activate_document_session(*target);
        show_file_info_dialog(/*watermarks_scan*/ true);
      }
    });
  });
}

MainWindow::CloseBatchScope::CloseBatchScope(MainWindow& window, std::vector<std::int64_t> session_ids)
    : window_(window) {
  if (!window_.close_batch_.has_value()) {
    window_.close_batch_ = CloseBatch{std::move(session_ids), false};
    owns_ = true;
  }
}

MainWindow::CloseBatchScope::~CloseBatchScope() {
  if (owns_) {
    window_.close_batch_.reset();
  }
}

bool MainWindow::confirm_close_session(DocumentSession& target_session) {
  if (target_session.script_copy_return_session || !session_is_modified(target_session)) {
    return true;
  }
  if (unattended_automation()) {
    return false;
  }
  const auto in_batch = [this](std::int64_t id) {
    return close_batch_.has_value() && std::ranges::find(close_batch_->pending_ids, id) !=
                                           close_batch_->pending_ids.end();
  };
  const auto leave_batch = [this](std::int64_t id) {
    if (close_batch_.has_value()) {
      std::erase(close_batch_->pending_ids, id);
    }
  };
  // No to All was answered earlier in this batch: the documents it covers close
  // unsaved. A document outside the batch (a kept Edit Contents tab closed with its
  // parent) still gets its own question.
  if (close_batch_.has_value() && close_batch_->discard_all && in_batch(target_session.session_id)) {
    leave_batch(target_session.session_id);
    return true;
  }

  // Yes whose save does not settle the document (Save As cancelled, a format question
  // declined, a write error, a flattened copy that leaves the layers unsaved) asks again
  // about the same document; only Cancel here ends a close or quit (GitHub issue 359).
  const auto session_id = target_session.session_id;
  for (;;) {
    auto* live_session = session_with_id(session_id);
    if (live_session == nullptr) {
      return false;
    }
    if (!session_is_modified(*live_session)) {
      return true;
    }
    const auto title = live_session->title.isEmpty() ? tr("Untitled") : live_session->title;
    // The helper labels Save / Discard / Cancel as Yes / No / Cancel with Y, N and C
    // underlined, and keeps S and D as aliases (GitHub issues 70 and 240). Yes is the
    // default; the text stays a yes/no question. The name is quoted so it reads apart
    // from the question (GitHub issue 605).
    // No to All only while another document in the batch still waits with unsaved
    // changes; the last one asked keeps the three answers (local-041).
    auto buttons = QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel;
    if (close_batch_.has_value()) {
      const bool others_waiting = std::ranges::any_of(close_batch_->pending_ids, [&](std::int64_t id) {
        const auto* other = id == session_id ? nullptr : session_with_id(id);
        return other != nullptr && !other->script_copy_return_session && session_is_modified(*other);
      });
      if (others_waiting) {
        buttons |= QMessageBox::NoToAll;
      }
    }
    const auto answer =
        show_warning_message(this, tr("Save changes?"), tr("Save changes to \"%1\" before closing?").arg(title),
                             buttons, QMessageBox::Save, QStringLiteral("saveChangesMessageBox"));
    if (answer == QMessageBox::Cancel) {
      return false;
    }
    if (answer == QMessageBox::NoToAll) {
      if (close_batch_.has_value()) {
        close_batch_->discard_all = true;
      }
      leave_batch(session_id);
      return true;
    }
    if (answer == QMessageBox::Discard) {
      leave_batch(session_id);
      return true;
    }
    if (auto* saving = session_with_id(session_id); saving != nullptr && maybe_save_session(*saving)) {
      leave_batch(session_id);
      return true;
    }
  }
}

bool MainWindow::maybe_save_session(DocumentSession& target_session) {
  if (!sessions_.contains(target_session)) {
    return false;
  }

  // save_document() saves the ACTIVE session, so the target must be activated
  // first (raising its float window when it lives in one).
  activate_document_session(target_session);
  return save_document() && !session_is_modified(target_session);
}

bool MainWindow::session_is_modified(const DocumentSession& target_session) const noexcept {
  return target_session.revision != target_session.saved_revision;
}

bool MainWindow::has_unsaved_documents() const noexcept {
  for (const auto& target_session : sessions_) {
    if (!target_session->script_copy_return_session && session_is_modified(*target_session)) {
      return true;
    }
  }
  return false;
}

QString MainWindow::session_display_title(const DocumentSession& target_session) const {
  auto title = target_session.title.isEmpty() ? tr("Untitled") : target_session.title;
  if (session_is_modified(target_session)) {
    title.append(QStringLiteral("*"));
  }
  return title;
}

QString MainWindow::session_file_path_text(const DocumentSession& target_session) {
  return target_session.path.isEmpty() ? QString() : QDir::toNativeSeparators(target_session.path);
}

QString MainWindow::session_no_file_text(const DocumentSession& target_session) {
  if (target_session.smart_object_link.has_value() && !target_session.smart_object_link->external) {
    // An embedded Smart Object's contents: Save commits them into the parent document.
    if (const auto* parent = session_with_id(target_session.smart_object_link->parent_session_id);
        parent != nullptr) {
      return tr("Smart Object in %1").arg(parent->title.isEmpty() ? tr("Untitled") : parent->title);
    }
    return tr("Smart Object contents");
  }
  return tr("Not saved yet");
}

void MainWindow::set_document_tab_label(int tab_index, const DocumentSession& target_session) {
  if (document_tabs_ == nullptr || tab_index < 0 || tab_index >= document_tabs_->count()) {
    return;
  }
  const auto title = session_display_title(target_session);
  if (document_tabs_->tabText(tab_index) != title) {
    document_tabs_->setTabText(tab_index, title);
  }
  // Two open files with one name tell apart by their folders (local-032).
  auto tooltip = session_file_path_text(target_session);
  if (tooltip.isEmpty()) {
    tooltip = session_no_file_text(target_session);
  }
  if (document_tabs_->tabToolTip(tab_index) != tooltip) {
    document_tabs_->setTabToolTip(tab_index, tooltip);
  }
}

void MainWindow::rebuild_window_document_entries() {
  if (window_documents_menu_ == nullptr) {
    return;
  }
  for (auto* action : window_document_actions_) {
    window_documents_menu_->removeAction(action);
    delete action;
  }
  window_document_actions_.clear();
  const auto* active = active_session();
  int number = 0;
  for (const auto& target_session : sessions_) {
    if (target_session == nullptr) {
      continue;
    }
    ++number;
    // One digit each: a tenth document's "&10" would answer to 1 beside the first one's.
    const auto label = number < 10 ? QStringLiteral("&%1 %2") : QStringLiteral("%1 %2");
    auto* action = new QAction(label.arg(number).arg(escape_qaction_ampersands(session_display_title(*target_session))),
                               window_documents_menu_);
    action->setObjectName(QStringLiteral("windowDocument%1Action").arg(number));
    action->setProperty(kCommandSearchDataEntryProperty, true);
    action->setProperty(kCommandSearchKindProperty, static_cast<int>(CommandSearchKind::open_document));
    action->setCheckable(true);
    action->setChecked(target_session.get() == active);
    const auto session_id = target_session->session_id;
    connect(action, &QAction::triggered, this, [this, session_id] {
      // By id: the session may have closed between the menu opening and the click.
      if (auto* chosen = session_with_id(session_id); chosen != nullptr) {
        activate_document_session(*chosen);
      }
    });
    window_documents_menu_->addAction(action);
    window_document_actions_.push_back(action);
  }
  const bool any_document = !window_document_actions_.empty();
  window_documents_menu_->menuAction()->setVisible(any_document);
  if (window_documents_separator_ != nullptr) {
    window_documents_separator_->setVisible(any_document);
  }
}

void MainWindow::refresh_document_tab_titles() {
  if (document_tabs_ == nullptr) {
    return;
  }
  for (int index = 0; index < document_tabs_->count(); ++index) {
    auto* canvas = dynamic_cast<CanvasWidget*>(document_tabs_->widget(index));
    const auto* target_session = session_for_canvas(canvas);
    if (target_session == nullptr) {
      continue;
    }
    set_document_tab_label(index, *target_session);
  }
  for (const auto& target_session : sessions_) {
    if (target_session->float_window != nullptr) {
      target_session->float_window->setWindowTitle(session_display_title(*target_session));
    }
  }
  refresh_document_window_title();
  refresh_properties_document_path();
}

void MainWindow::refresh_document_window_title() {
#ifdef Q_OS_WASM
  // Every change to a document's "*" (edit, undo to clean, save, open, close) ends here.
  set_wasm_page_has_unsaved_work(has_unsaved_documents());
#endif
  refresh_revert_action();
  if (!has_active_document()) {
#ifdef Q_OS_MACOS
    setWindowFilePath(QString());
    setWindowModified(false);
#endif
    setWindowTitle(QStringLiteral("Patchy"));
    return;
  }

  const auto& active_session = session();
  auto title = active_session.title.isEmpty() ? tr("Untitled") : active_session.title;
  const bool modified = session_is_modified(active_session);
#ifdef Q_OS_MACOS
  // macOS titlebar conventions: windowFilePath drives the document proxy icon and
  // Cmd-click path menu (empty for never-saved documents), windowModified draws the
  // dirty dot in the close button, and Qt substitutes the [*] placeholder per-platform.
  setWindowFilePath(active_session.path);
  setWindowTitle(title + QStringLiteral("[*]"));
  setWindowModified(modified);
#else
  if (modified) {
    title.append(QStringLiteral("*"));
  }
  setWindowTitle(title);
#endif
}

void MainWindow::set_session_saved(DocumentSession& target_session) {
  DocumentSaveCoordinator::mark_saved(target_session);
#ifndef Q_OS_WASM
  // The file on disk is now the newest state; the recovery copy is stale.
  discard_recovery_for_session(target_session.session_id);
#endif
  refresh_document_tab_titles();  update_undo_redo_actions();
  refresh_document_info();
}

void MainWindow::mark_session_modified(DocumentSession& target_session) {
  target_session.advance_revision();
  refresh_document_tab_titles();
  update_undo_redo_actions();
  refresh_document_info();
}

MainWindow::DocumentSession* MainWindow::session_for_canvas(CanvasWidget* canvas) noexcept {
  return sessions_.find_by_canvas(canvas);
}

const MainWindow::DocumentSession* MainWindow::session_for_canvas(CanvasWidget* canvas) const noexcept {
  return sessions_.find_by_canvas(canvas);
}

MainWindow::DocumentSession* MainWindow::session_with_id(std::int64_t session_id) noexcept {
  return sessions_.find_by_id(session_id);
}

std::vector<MainWindow::DocumentSession*> MainWindow::open_smart_object_child_sessions(
    std::int64_t parent_session_id) {
  return sessions_.smart_object_children(parent_session_id);
}

MainWindow::DocumentSession* MainWindow::session_for_file_path(const QString& path) {
  const auto key = file_identity_key(path);
  if (key.isEmpty()) {
    return nullptr;
  }
  for (const auto& candidate : sessions_) {
    if (candidate != nullptr && !candidate->path.isEmpty() && file_identity_key(candidate->path) == key) {
      return candidate.get();
    }
  }
  return nullptr;
}

void MainWindow::activate_document_session(DocumentSession& target_session) {
  if (target_session.float_window != nullptr) {
    if (target_session.float_window->isMinimized()) {
      // show() is a no-op on a minimized window; the user must SEE the document
      // this activation is about (e.g. its save prompt during Close All).
      target_session.float_window->showNormal();
    } else {
      target_session.float_window->show();
    }
    target_session.float_window->raise();
    target_session.float_window->activateWindow();
  } else if (document_tabs_ != nullptr) {
    if (const auto index = document_tabs_->indexOf(target_session.canvas); index >= 0) {
      // Blocked so the explicit call below is the single activation (an unblocked
      // setCurrentIndex would run the whole panel-refresh pass twice).
      const QSignalBlocker blocker(document_tabs_);
      document_tabs_->setCurrentIndex(index);
    }
  }
  activate_document_canvas(target_session.canvas);
}

Document& MainWindow::document() {
  auto* target_session = active_session();
  if (target_session == nullptr) {
    throw std::logic_error("No active document");
  }
  return target_session->document;
}

const Document& MainWindow::document() const {
  const auto* target_session = active_session();
  if (target_session == nullptr) {
    throw std::logic_error("No active document");
  }
  return target_session->document;
}

MainWindow::DocumentSession& MainWindow::session() {
  auto* target_session = active_session();
  if (target_session == nullptr) {
    throw std::logic_error("No active document session");
  }
  return *target_session;
}

const MainWindow::DocumentSession& MainWindow::session() const {
  const auto* target_session = active_session();
  if (target_session == nullptr) {
    throw std::logic_error("No active document session");
  }
  return *target_session;
}

bool MainWindow::has_active_document() const noexcept {
  return active_session() != nullptr;
}

}  // namespace patchy::ui
