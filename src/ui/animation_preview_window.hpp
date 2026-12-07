#pragma once

#include "core/document.hpp"

#include <QDialog>
#include <QTimer>

#include <cstdint>
#include <functional>
#include <optional>
#include <utility>
#include <vector>

class QAbstractButton;
class QCheckBox;
class QFrame;
class QDoubleSpinBox;
class QEvent;
class QLabel;
class QPushButton;
class QShowEvent;

namespace patchy::ui {

// The layers panel's film button opens this small floating tool window. Play hides every
// top-level layer except the current frame and cycles through the layers that were
// visible when playback started (every top-level layer with "Play hidden layers"), top to
// bottom (the GIF and WebP export order); Stop restores the visibility captured at start.
// A trailing "0.25s" layer-name token overrides the default frame delay, matching the
// export, unless "Ignore delays in layer names" is on; the "Default frame delay" field (a
// seconds spin box with 0.1 s steps and a presets drop-down) edits the shared
// saveOptions/animationFrameDelayMs default. "Play in reverse" plays the frames bottom to
// top (GitHub issue 665). "Play selected layers only" (GitHub issue 780) plays the frames
// selected in the Layers panel and leaves every other layer as it is. Those checkboxes affect
// the preview only, never what export writes. "Keep earlier frames" (GitHub issue 780) leaves
// each played frame showing, so the last one shows them all; the animated exports have the
// same option and share its setting (saveOptions/animationKeepEarlierFrames).
// The note at the bottom closes with its x and comes back from the info mark beside
// the Playback title (GitHub issue 666); both choices persist. Playback
// mutates visibility directly (visibility is deliberately non-undoable and does not dirty
// the session) and never outlives its document: MainWindow stops playback on tab switches
// and before a session's document is destroyed, and stop re-checks the provider anyway.
class AnimationPreviewWindow : public QDialog {
  Q_OBJECT

public:
  // document_provider returns the ACTIVE document (or null), pulled fresh at play start
  // and on every advance; playback aborts without restoring if it stops matching the
  // document playback started on. visuals_changed repaints after visibility mutations:
  // final_refresh false is the per-frame path (canvas plus a cheap panel eye sync), true
  // runs once after stop (full panel refresh). apply_selection_frame_time stamps (a value)
  // or strips (nullopt) the trailing frame-time name token on the layers-panel selection;
  // the window stops playback first so the caller's undo snapshot never captures a preview
  // frame's visibility. all_layers widens it from the selection to every top-level layer.
  // reverse_selected_layers is Layer > Arrange > Reverse (the window stops playback first, as
  // for the name edits): reversing a copied run of frames makes a bounce.
  // selected_layer_ids gives the Layers panel's selection, read when playback starts
  // ("Play selected layers only").
  AnimationPreviewWindow(
      std::function<Document*()> document_provider, std::function<void(bool final_refresh)> visuals_changed,
      std::function<void(std::optional<std::uint32_t> delay_ms, bool all_layers)> apply_frame_time,
      std::function<void()> reverse_selected_layers, std::function<std::vector<LayerId>()> selected_layer_ids,
      QWidget* parent);

  [[nodiscard]] bool playing() const noexcept { return playback_document_ != nullptr; }
  void toggle_playback();
  void start_playback();
  // restore_visibility puts every surviving top-level layer back to its captured state
  // (skipped defensively when the playback document is no longer the provider's).
  void stop_playback(bool restore_visibility);
  // Stops with restore only when `document` is the one playback started on. MainWindow
  // calls this on tab switches (while the outgoing document is still active) and before a
  // closing session's document is destroyed.
  void stop_playback_for(const Document* document);
  // Restore the captured visibility into a snapshot or the live playback document.
  void restore_authored_visibility(const Document& source, Document& target) const;
  // Advances to the next frame and rearms the timer; public so tests can step
  // deterministically (the playback timer calls this).
  void advance_frame();
  // The display time of the current frame, as the timer uses it (name token unless names
  // are ignored, else the default frame delay, floored so 0-delay frames cannot spin the
  // event loop).
  [[nodiscard]] int current_frame_delay_ms() const;
  // The committed "Default frame delay" value.
  [[nodiscard]] int default_frame_delay_ms() const noexcept { return default_delay_ms_; }

  // Every dismissal funnels here and stops playback with restore (see TilePreviewWindow's
  // header note: never override reject() to call close()).
  void done(int result) override;

protected:
  void showEvent(QShowEvent* event) override;
  // Coming back to the window re-reads "Keep earlier frames": an export dialog may have
  // changed the shared setting meanwhile.
  void changeEvent(QEvent* event) override;

private:
  // "Play hidden layers" is greyed out while "Play selected layers only" is ticked (selected
  // layers play hidden or not); it keeps its tick and saved setting. Sets its tooltip to match.
  void sync_play_hidden_enabled();
  // Shows the current frame (apply_frame_visibility), updates the counter and arms the timer.
  void show_current_frame();
  // Sets every captured layer's visibility for the current frame: the frame and the "all"
  // groups holding it show (with "Keep earlier frames" also the frames played before it),
  // the other frames hide, and every layer that is not a playing frame keeps its own state.
  void apply_frame_visibility();
  [[nodiscard]] std::uint32_t frame_delay_ms(std::size_t index) const;
  void update_playback_controls();
  // "Frame n/N" for the current frame, numbered in the export's top-first order, so a
  // reversed play counts down.
  void update_frame_status();
  // Shows or hides the note (and the info mark that brings it back), saving the choice when
  // persist is set, and refits the window's height.
  void set_note_closed(bool closed, bool persist);
  // The height the content needs at the current width, as the window's minimum and height.
  void fit_height_to_content();
  // Commits a default delay (clamped): the field's value, and the shared settings keys
  // when persist is set.
  void set_default_delay_ms(int delay_ms, bool persist);

  std::function<Document*()> provider_;
  std::function<void(bool final_refresh)> visuals_changed_;
  std::function<void(std::optional<std::uint32_t> delay_ms, bool all_layers)> apply_frame_time_;
  std::function<void()> reverse_selected_layers_;
  std::function<std::vector<LayerId>()> selected_layer_ids_;
  QTimer timer_;
  QPushButton* play_button_{nullptr};
  QDoubleSpinBox* delay_spin_{nullptr};
  QLabel* delay_label_{nullptr};
  QLabel* time_label_{nullptr};
  int default_delay_ms_{0};
  QCheckBox* ignore_name_delays_check_{nullptr};
  QCheckBox* play_hidden_check_{nullptr};
  QCheckBox* play_reverse_check_{nullptr};
  QCheckBox* play_selected_check_{nullptr};
  QCheckBox* keep_earlier_check_{nullptr};
  QFrame* note_{nullptr};
  QAbstractButton* note_info_button_{nullptr};
  QCheckBox* all_layers_check_{nullptr};
  QDoubleSpinBox* selection_time_spin_{nullptr};
  QLabel* status_label_{nullptr};

  // Playback state; playback_document_ doubles as the playing flag.
  Document* playback_document_{nullptr};
  struct PreviewFrame {
    LayerId id{0};                     // the frame's layer
    std::vector<LayerId> containers;   // the "all" groups holding it, outermost first
  };
  // The frames at start in play order (bottom first when reversed): every frame, or with
  // "Play selected layers only" the selected ones when there are two or more.
  std::vector<PreviewFrame> frames_;
  bool frames_reversed_{false};       // frames_ runs bottom to top
  // At start: every top-level layer and every layer inside an "all" group (animation_frames.hpp).
  std::vector<std::pair<LayerId, bool>> saved_visibility_;
  std::size_t frame_index_{0};
};

}  // namespace patchy::ui
