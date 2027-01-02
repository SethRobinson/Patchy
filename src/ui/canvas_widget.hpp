#pragma once

#include "ui/script_stroke.hpp"
#include "ui/canvas_types.hpp"
#include "ui/canvas_view_transform.hpp"
#include "ui/coalesced_pointer_input.hpp"

#include "color/color_management.hpp"

#include "core/artboard.hpp"
#include "core/channel_view.hpp"
#include "core/clone_source_transform.hpp"
#include "core/color_replace.hpp"
#include "core/document.hpp"
#include "core/exemplar_inpaint.hpp"
#include "core/gradient_fill_drag.hpp"
#include "core/hdr_color.hpp"
#include "core/layer_alignment.hpp"
#include "core/layer_tree.hpp"
#include "core/magnetic_lasso.hpp"
#include "core/text_path.hpp"
#include "core/path_point_edits.hpp"
#include "core/pattern_resource.hpp"
#include "core/pixel_tools.hpp"
#include "core/selection_brush.hpp"
#include "core/spot_heal.hpp"
#include "core/stroke_stabilizer.hpp"
#include "core/warp_mesh.hpp"
#include "ui/curves_clipping_preview.hpp"
#include "ui/drag_edge_scroll.hpp"
#include "ui/image_document_io.hpp"
#include "ui/measurement_units.hpp"
#include "ui/opacity_value.hpp"
#include "ui/painted_pixel_outline.hpp"
#include "ui/pointer_lock.hpp"
#include "ui/ruler_tool.hpp"
#include "ui/selection_outline.hpp"
#include "ui/stroke_pixel_map.hpp"
#include "ui/vector_preview_renderer.hpp"
#include "ui/view_extras.hpp"
#include "ui/wheel_input.hpp"

#include <QBasicTimer>
#include <QBrush>
#include <QColor>
#include <QCursor>
#include <QElapsedTimer>
#include <QEvent>
#include <QHash>
#include <QImage>
#include <QLine>
#include <QList>
#include <QPixmap>
#include <QPoint>
#include <QPointF>
#include <QPointer>
#include <QPolygon>
#include <QRect>
#include <QRectF>
#include <QTransform>
#include <QRegion>
#include <QSize>
#include <QString>
#include <QStringList>
#include <QWidget>
#include <QWindow>

#include <array>
#include <atomic>
#include <cstdint>
#include <chrono>
#include <map>
#include <set>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <future>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

class QAction;
class QPainter;
class QMenu;
class QEvent;
class QHideEvent;
class QResizeEvent;
class QScrollBar;
class QTabletEvent;

namespace patchy {
struct PixelPresence;
struct PreviewScaleCache;
enum class LiveShapeKind : std::uint8_t;
enum class PathCombineOp : std::uint8_t;
struct PathAnchor;
struct PathSubpath;
struct VectorPath;
}

namespace patchy::ai {
class InferenceCancel;
struct SamEmbedding;
}

namespace patchy::ui {

class CanvasBrushPanel;

// The non-default part of a linked raster mask, cropped out once per layer
// content revision so a Free Transform preview frame resamples only the
// painted area and never rescans the stored buffer (canvas_widget_transform.cpp).
struct TransformLinkedMaskSource {
  std::uint64_t content_revision{0};
  Rect bounds{};  // document rect of `pixels`
  std::uint8_t default_color{255};
  PixelBuffer pixels{};  // copy-on-write; empty when the mask is uniformly its default
};

// What a Move-tool click or selection rectangle picks for the artwork under it
// (Photoshop's Auto-Select Layer/Group choice): the leaf itself, or the outermost
// group holding it (inside an artboard, the outermost group within it).
enum class MoveAutoSelectTarget : std::uint8_t { Layer, Group };
// Persisted under this settings key as "layer" or "group": permanent tokens. An
// unknown token reads as Layer.
inline constexpr char kMoveAutoSelectTargetSettingsKey[] = "tools/moveAutoSelectTarget";
[[nodiscard]] QString move_auto_select_target_token(MoveAutoSelectTarget target);
[[nodiscard]] MoveAutoSelectTarget move_auto_select_target_from_token(const QString& token);

class CanvasWidget final : public QWidget {
  Q_OBJECT

public:
  using LocalToneRange = patchy::ui::LocalToneRange;

  using SpongeMode = patchy::ui::SpongeMode;

  using SelectionMode = patchy::ui::SelectionMode;

  // Pen hover context: what a left click would do at the hovered point. The
  // values are contiguous; the cursors TU indexes a per-state cache by them.
  using PenHoverAction = patchy::ui::PenHoverAction;

  using MarqueeStyle = patchy::ui::MarqueeStyle;

  // Patch tool drag semantics (Photoshop parity). Source: the dragged-FROM
  // region is healed with the dragged-TO pixels. Destination: a copy of the
  // region is dragged to a new spot and healed in there.
  using PatchToolMode = patchy::ui::PatchToolMode;
  using ContentAwareMoveMode = patchy::ui::ContentAwareMoveMode;
  using ContentAwareMoveDestination = patchy::ui::ContentAwareMoveDestination;
  using HealingMode = patchy::ui::HealingMode;

  // The shape a Rectangular or Elliptical Marquee drag-out committed, kept so
  // its edges and corners can be dragged afterwards (the selection is then
  // re-rasterized from this rather than scaled). Set only by a Replace-mode
  // marquee commit; moves translate it; every other selection write clears it.
  using MarqueeShape = patchy::ui::MarqueeShape;

  // Full selection state, captured so selection edits (marquee/lasso/wand drags,
  // Select All, Deselect, Invert, ...) can participate in the undo/redo history.
  using SelectionSnapshot = patchy::ui::SelectionSnapshot;

  // Tools whose combine mode (New/Add/Subtract/Intersect) is tracked separately,
  // so switching between e.g. Lasso and Marquee preserves each tool's own mode.
  static constexpr std::size_t kSelectionToolCount = patchy::ui::kSelectionToolCount;
  [[nodiscard]] static int selection_tool_index(CanvasTool tool) noexcept;

  using LayerEditTarget = patchy::ui::LayerEditTarget;
  // A read-only grayscale view of one color component or ink plate of the composite.
  [[nodiscard]] static constexpr bool is_component_preview(LayerEditTarget target) noexcept {
    return target == LayerEditTarget::ComponentRed || target == LayerEditTarget::ComponentGreen ||
           target == LayerEditTarget::ComponentBlue || is_cmyk_plate(target);
  }
  [[nodiscard]] static constexpr bool is_cmyk_plate(LayerEditTarget target) noexcept {
    return target == LayerEditTarget::ComponentCyan || target == LayerEditTarget::ComponentMagenta ||
           target == LayerEditTarget::ComponentYellow || target == LayerEditTarget::ComponentBlack;
  }

  using MaskDisplayMode = patchy::ui::MaskDisplayMode;

  using DocumentChangeReason = patchy::ui::DocumentChangeReason;

  // Persisted as an int (`tools/transformInterpolation`): append only. Automatic
  // resolves per resample from the output area, like Image Size (docs/resampling.md).
  using TransformInterpolation = patchy::ui::TransformInterpolation;

  struct TransformControlsState {
    bool active{false};
    CanvasAnchor reference_point{CanvasAnchor::Center};
    QPointF reference_position{};
    double scale_x_percent{100.0};
    double scale_y_percent{100.0};
    double rotation_degrees{0.0};
    TransformInterpolation interpolation{TransformInterpolation::Bicubic};
    // Extent the scale percentages are relative to (the session's original rect, or
    // the passive box itself), so unit entry can convert "200 px" into a percent.
    QSizeF original_size{};
  };

  using RenderCacheDiagnostics = CanvasRenderCacheDiagnostics;

  using PenInputSettings = patchy::ui::PenInputSettings;

  struct PenInputSample {
    enum class PointerType {
      Unknown,
      Pen,
      Eraser,
      Cursor
    };

    QPointF widget_position{};
    QPointF document_position{};
    float pressure{1.0F};
    bool pressure_available{false};
    float x_tilt{0.0F};
    float y_tilt{0.0F};
    bool tilt_available{false};
    float tangential_pressure{0.0F};
    bool tangential_pressure_available{false};
    double rotation_degrees{0.0};
    bool rotation_available{false};
    float z{0.0F};
    bool z_available{false};
    PointerType pointer_type{PointerType::Unknown};
    qint64 device_id{-1};
    Qt::MouseButton button{Qt::NoButton};
    Qt::MouseButtons buttons{Qt::NoButton};
    Qt::KeyboardModifiers modifiers{Qt::NoModifier};
  };

  explicit CanvasWidget(QWidget* parent = nullptr);

  void set_document(Document* document);
  // set_document for the same document after its canvas grew by an artboard edit
  // (docs/artboards.md): the old frame, moved by `document_shift`, stays on screen as the
  // stale frame the refresh replaces, instead of a blank canvas.
  void set_document_after_canvas_growth(Document* document, QPoint document_shift);
  [[nodiscard]] bool pointer_gesture_active() const noexcept;
  // True while cursor() is the Hand's: the Hand tool, Space held, or the Hand's drag in flight
  // (the open or closed hand, the Zoom tool's magnifier for Ctrl and Alt, or the Rotate View
  // tool's cursor for Shift). The main window
  // shows that cursor application-wide while it holds Space for a panel (GitHub issue 865).
  [[nodiscard]] bool hand_cursor_shown() const noexcept {
    return hand_drag_mode_ != HandDragMode::None || spacebar_panning_ || tool_ == CanvasTool::Pan;
  }
  [[nodiscard]] double zoom() const noexcept;
  void set_zoom(double zoom);
  // The zoom the user sees: document pixels per DEVICE pixel, so 100% is one
  // document pixel per screen pixel on every display (Photoshop's rule; GitHub
  // issue 75). zoom() stays the logical, widget-unit scale that every geometry
  // caller uses; the two differ by devicePixelRatioF() on a scaled display.
  // Readouts, presets, the status box and scripting speak view zoom.
  [[nodiscard]] double view_zoom() const noexcept;
  // The lowest view zoom for the open document: 0.01%, or where its longer side would be
  // 8 screen pixels if that is higher, never above 100% (GitHub issue 865). Every zoom
  // path clamps to it, so a small canvas never shrinks out of sight.
  [[nodiscard]] double minimum_view_zoom() const noexcept;
  void set_view_zoom(double view_zoom);
  void set_view_zoom_centered(double view_zoom);
  // Absolute zoom anchored at the viewport center, Photoshop-style: the anchor
  // is clamped to the document bounds (so a view left off-center never pins
  // grey margin), then per axis the document is centered when it fits the
  // viewport and clamped to show no grey past its edges when it overflows. UI
  // zoom presets (menu Zoom In/Out, Actual Pixels, the zoom-tool double-click,
  // the status-bar zoom box) must use this (through set_view_zoom_centered)
  // instead of set_zoom, which preserves pan and can leave the canvas mostly
  // off screen.
  void set_zoom_centered(double zoom);
  // View rotation (docs/view-navigation-rotation.md): the on-screen angle of the
  // document in degrees, clockwise, wrapped into (-180, 180]. It turns only the view;
  // the pixels never change. Setting it pivots on the view area's center, keeping the
  // document point there in place. Per canvas, not saved, like zoom. This is the user's
  // angle: the turn a Crop session adds while the image moves under the box (GitHub
  // issue 699) is kept apart and goes away with the session.
  [[nodiscard]] double view_rotation() const noexcept;
  void set_view_rotation(double degrees);
  // View > Rotate View > Flip Horizontal and Flip Vertical (GitHub issue 865): mirror the
  // view left to right or top to bottom, combined with each other and with the rotation
  // (the document is mirrored, then turned). Only the view flips; the pixels never change.
  // Setting one mirrors about the view area's center. Per canvas, not saved and not an
  // undo step, like the rotation. Both on is the picture of a half turn, but each keeps
  // its own state.
  [[nodiscard]] bool view_flipped_horizontally() const noexcept { return view_flipped_horizontally_; }
  [[nodiscard]] bool view_flipped_vertically() const noexcept { return view_flipped_vertically_; }
  void set_view_flipped_horizontally(bool flipped);
  void set_view_flipped_vertically(bool flipped);
  // Reset View: upright and unflipped again, pivoting on the view area's center.
  void reset_view_turn();
  // The current document <-> widget mapping (zoom, pan and rotation together).
  [[nodiscard]] CanvasViewTransform view_transform() const noexcept;
  // True while a Rotate View tool drag is turning the view.
  [[nodiscard]] bool rotating_view() const noexcept;
  // True while the view is upright (rotation 0, not flipped): the axis-aligned fast paths apply.
  [[nodiscard]] bool view_axis_aligned() const noexcept;
  // In-canvas seamless tiling mode (View > Seamless Tiling > Seamless Tiling in Window): paints wrap
  // copies of the committed composite around the document so tile seams are visible
  // and update live while painting. Overlays/gizmos and session previews stay on the
  // center tile by design. Per-canvas (per-document) state, default off.
  void set_show_outside_canvas(bool enabled);
  void set_tiling_preview_enabled(bool enabled);
  [[nodiscard]] bool tiling_preview_enabled() const noexcept;
  void zoom_at_widget_point(QPointF widget_position, double factor);
  // Smooth wheel zoom (docs/view-navigation-wheel.md, "Smooth wheel zoom"): the same step as
  // zoom_at_widget_point, reached over kZoomAnimationMs. A step asked for while one is on
  // its way starts from the view shown and ends where both steps end without animation.
  // Every other view command finishes the running step first (finish_zoom_animation).
  // Offscreen (the test suites) the step lands at once unless a test pins a duration.
  static constexpr int kZoomAnimationMs = 120;
  static constexpr int kZoomAnimationTickMs = 8;
  void zoom_at_widget_point_animated(QPointF widget_position, double factor);
  void finish_zoom_animation();
  [[nodiscard]] bool zoom_animation_active() const noexcept;
  static void set_zoom_animation_duration_for_testing(std::optional<int> milliseconds);
  // What paces the glide's frames. Timer: an 8 ms timer, for platforms that show a paint
  // as soon as it is made. WindowUpdates: one frame per QWindow::requestUpdate, for the web
  // build, where a paint only reaches the page when Qt's loop returns to the browser and
  // a timer that is always overdue never lets it (the glide then showed one frame, late).
  enum class ZoomAnimationDriver { Timer, WindowUpdates };
  static void set_zoom_animation_driver_for_testing(std::optional<ZoomAnimationDriver> driver);
  // Shows the frame at `progress` (0 to 1) of the running step, as a timer tick would.
  void step_zoom_animation_for_testing(double progress);
  // A precision touchpad's pan or pinch step from Direct Manipulation on Windows
  // (touchpad_manipulation.hpp): pans by `pan_delta` widget pixels, or zooms by
  // `zoom_factor` about `anchor_widget` when the factor is not 1. Dropped, like a
  // two-finger scroll, while a pointer gesture or a processing wait is live.
  void apply_touchpad_manipulation(QPointF pan_delta, double zoom_factor, QPointF anchor_widget);
  [[nodiscard]] bool accepts_touchpad_manipulation() const noexcept;
  void set_wheel_zooms(bool enabled) noexcept;
  [[nodiscard]] bool wheel_zooms() const noexcept;
  // Wheel input comes in two kinds (docs/view-navigation.md): a continuous two-finger
  // scroll always pans in 2D, a stepped wheel follows wheel_zooms().
  // wheel_event_is_continuous_scroll knows a scroll by its phase (macOS, Wayland); where
  // none arrives (Windows, X11, browsers) the canvas asks wheel_input.hpp, steered by
  // scroll_device(). wheel_zoom_factor is the zoom step for one event of either kind.
  [[nodiscard]] static bool wheel_event_is_continuous_scroll(const QWheelEvent& event) noexcept;
  [[nodiscard]] static double wheel_zoom_factor(const QWheelEvent& event) noexcept;
  [[nodiscard]] static double continuous_scroll_zoom_factor(double pixels) noexcept;
  void set_scroll_device(ScrollDevicePreference preference) noexcept;
  [[nodiscard]] ScrollDevicePreference scroll_device() const noexcept;
  // Scrubby Zoom (docs/view-navigation-zoom-tool.md): a Zoom tool drag zooms live about
  // the press point instead of drawing a marquee. Persisted by MainWindow as
  // tools/zoomScrubby; default off.
  void set_zoom_scrubby(bool enabled) noexcept;
  [[nodiscard]] bool zoom_scrubby() const noexcept;
  // Zoom tool click direction (the options-bar Zoom In / Zoom Out toggle,
  // tools/zoomToolZoomsOut). Alt inverts whichever direction is active.
  void set_zoom_tool_zooms_out(bool enabled);
  [[nodiscard]] bool zoom_tool_zooms_out() const noexcept;
  // Zooms so the document covers the viewport (the larger axis ratio, where
  // fit_to_view uses the smaller) and centers it.
  void fill_to_view();
  // The part of the widget the document shows in: the widget less the ruler
  // band (when rulers are on) and the scroll bars (shown whenever a document
  // is open). Fit, Fill, Zoom-tool marquee and centering place the document
  // in it (GitHub issue 301, docs/view-navigation.md "View area").
  [[nodiscard]] QRectF view_content_rect() const;
  // Keeps a child widget drawn over the document (the Type tool's editor, its box overlay,
  // handles, bands and rotate zones) inside view_content_rect, so it never covers the rulers or
  // the scroll bars and pointer presses there reach them (GitHub issue 795). The child's mask
  // becomes `shape` (child coordinates; the whole child when absent) less everything outside
  // the view, and is re-applied whenever the child moves or resizes, the rulers toggle or the
  // canvas resizes. Call it again whenever the shape changes.
  void clip_child_to_view(QWidget& child, std::optional<QRegion> shape = std::nullopt);
  // True when the widget point is on one of the canvas's own scroll bars (shown ones only). A
  // press there scrolls the view and is no press on the document: an open text session stays
  // open through it (GitHub issue 806).
  [[nodiscard]] bool scroll_bar_at(QPoint widget_point) const;
  void refresh_tool_cursor();
  // The Type cursor names what lies under the pointer (type_tool_target_at), and that changes
  // without a pointer move when the view scrolls or zooms, the document changes or another path
  // is targeted: those call this, which re-applies the cursor while the Type tool hovers.
  void refresh_type_tool_cursor();
  // View > Fit on Screen: the whole document in the viewport, zooming in when it is small.
  void fit_to_view();
  // The logical zoom fit_to_view picks for the widget's current size (0 with no document
  // or no size yet).
  [[nodiscard]] double fit_logical_zoom() const;
  // The view a document opens with (File > Open and every other opening or new-document
  // path): a document larger than the viewport is fitted, a smaller one shows at 100% view
  // zoom, centered, as in other editors (GitHub issue 247).
  void fit_to_view_without_enlarging();
  // Recenters the document in the viewport at the current zoom. Used after
  // operations that change document geometry (crop, image/canvas resize,
  // canvas rotate), where the stale pan could otherwise leave the remaining
  // image mostly off screen.
  void center_document_in_view();
  // Home/End/Page Up/Page Down (GitHub issue 584, docs/view-navigation.md "Keyboard
  // scrolling"): the image's top-left or bottom-right corner to the matching corner of
  // the view area, or one view-area height (width) up, down, left or right, stopping at
  // the image's edge. An axis where the whole image fits does not move.
  enum class ViewScroll { TopLeft, BottomRight, PageUp, PageDown, PageLeft, PageRight };
  void scroll_view(ViewScroll scroll);
  // The Zoom-tool marquee and layer-thumbnail zoom: fits the rect (clipped to the document)
  // in the view area less Fit's margin a side, centered.
  void zoom_to_document_rect(QRect document_rect);
  // The same fit with a margin of `margin_per_side` view pixels (scripting
  // patchy.ui.zoomToRect). False, with the view unchanged, when the rect misses the document
  // or is a single point.
  bool zoom_to_document_rect(QRectF document_rect, double margin_per_side);
  // The document point at the view area's center (scripting patchy.ui.viewCenter).
  [[nodiscard]] QPointF view_center_document_point() const;
  // Places `document_point`, clamped into the document, at the view area's center, at the
  // current zoom or at `view_zoom` (clamped like set_view_zoom). Correct under rotation;
  // constrain_pan still applies (scripting patchy.ui.viewCenter and zoomTo).
  void center_view_on_document_point(QPointF document_point, std::optional<double> view_zoom = std::nullopt);
  void set_spacebar_panning(bool enabled);
  [[nodiscard]] bool begin_pan_at_global_position(QPoint global_position);
  [[nodiscard]] bool pan_to_global_position(QPoint global_position);
  [[nodiscard]] bool end_pan();
  void set_tool(CanvasTool tool);
  // The user picked a tool (the palette, its hotkey, or the same tool again): the next
  // Shift+click starts a new line instead of joining the last stroke (GitHub #662). Held or
  // temporary tools and document switches do not call this.
  void forget_stroke_connect_point();
  [[nodiscard]] CanvasTool tool() const noexcept;
  void set_edit_locked(bool locked) noexcept;
  [[nodiscard]] bool edit_locked() const noexcept;
  // A filter dialog that lets the selection change while it is open (local-028; "Selection
  // edits under a filter dialog" in docs/selection-tools.md): with this on, the edit lock
  // still passes left-button input of the selection tools, their arrow nudges and the
  // lasso keys. Everything else stays locked.
  void set_selection_edits_allowed_while_locked(bool allowed) noexcept;
  [[nodiscard]] bool selection_edits_allowed_while_locked() const noexcept;
  // Called before a press of a pixel-reading selection tool (Magic Wand, Quick Selection,
  // Magnetic Lasso, Object Selection) passes the lock, so the host can put the unfiltered
  // pixels back under the tool first.
  void set_selection_sampling_callback(std::function<void()> callback);
  void set_layer_edit_target(LayerEditTarget target) noexcept;
  [[nodiscard]] LayerEditTarget layer_edit_target() const noexcept;
  void set_document_channel_edit_target(ChannelId id, MaskDisplayMode mode = MaskDisplayMode::Grayscale);
  void set_component_channel_preview(LayerEditTarget component);
  // The color channels the canvas shows (docs/channels.md, "Channel visibility"): a view
  // mask over the cached composite, never pixels. Target changes keep it consistent
  // through channel_view_for_target.
  void set_channel_view(ChannelView view);
  [[nodiscard]] ChannelView channel_view() const noexcept;
  [[nodiscard]] static ChannelViewTarget channel_view_target_for(LayerEditTarget target) noexcept;
  [[nodiscard]] static LayerEditTarget layer_edit_target_for(ChannelViewTarget target) noexcept;
  [[nodiscard]] std::optional<ChannelId> active_document_channel_id() const noexcept;
  [[nodiscard]] bool editing_document_channel() const noexcept;
  [[nodiscard]] bool document_channel_is_editable() const noexcept;
  void set_mask_display_mode(MaskDisplayMode mode);
  [[nodiscard]] MaskDisplayMode mask_display_mode() const noexcept;
  void invalidate_mask_display();
  void set_auto_select_layer(bool enabled) noexcept;
  [[nodiscard]] bool auto_select_layer() const noexcept;
  void set_auto_select_target(MoveAutoSelectTarget target) noexcept;
  [[nodiscard]] MoveAutoSelectTarget auto_select_target() const noexcept;
  // The layers (or groups, under MoveAutoSelectTarget::Group) a Move-tool
  // selection rectangle would select if released now, in release order; empty
  // when no rectangle is being dragged.
  [[nodiscard]] std::vector<LayerId> move_layer_selection_preview_ids() const;
  void set_primary_color(QColor color);
  [[nodiscard]] QColor primary_color() const noexcept;
  void set_secondary_color(QColor color);
  [[nodiscard]] QColor secondary_color() const noexcept;
  // The colors' Intensity in stops (core/hdr_color.hpp, docs/high-bit-depth-color.md): 32-bit
  // layers paint the decoded color times 2^stops. A set_primary_color or set_secondary_color
  // that changes the color drops its side back to 0; the color window and the Color panel
  // set it after the color.
  [[nodiscard]] PaintIntensity& paint_intensity() noexcept { return paint_intensity_; }
  [[nodiscard]] const PaintIntensity& paint_intensity() const noexcept { return paint_intensity_; }
  // Palette-mode write constraint for the current document; null when palette mode
  // is off. palette_snap_for_edits() additionally returns null while a layer MASK
  // is the edit target (masks are grayscale coverage, never palette colors). The
  // cached LUT rebuilds when the document's palette_revision changes.
  [[nodiscard]] const PaletteSnapContext* palette_snap_context() const;
  [[nodiscard]] const PaletteSnapContext* palette_snap_for_edits() const;
  // Palette-mode WYSIWYG: snaps a display composite to the palette (hard 0/255
  // alpha) so the canvas shows exactly what indexed export produces, while layer
  // styles, text, and blend modes stay live in the document. No-op when palette
  // mode is off. Applied wherever images land in render_cache_.
  void quantize_image_for_palette_display(QImage& image) const;
  void set_brush_size(int size);
  // Uses the native brush renderer; the caller owns validation, undo, and refresh.
  QRect paint_script_stroke(const ScriptStroke& stroke, const std::function<bool(const QRect&)>& progress = {});
  [[nodiscard]] ScriptStroke current_script_brush() const;
  void apply_script_brush(const ScriptStroke& settings);
  [[nodiscard]] int brush_size() const noexcept;
  // A whole percentage, or an exact alpha (GitHub issue 891). brush_opacity() is the percentage
  // alone, rounded for an exact alpha: anything that copies the setting reads the value.
  void set_brush_opacity(int percent);
  void set_brush_opacity(OpacityValue opacity);
  [[nodiscard]] int brush_opacity() const noexcept;
  [[nodiscard]] OpacityValue brush_opacity_value() const noexcept;
  void set_brush_flow(int flow);
  [[nodiscard]] int brush_flow() const noexcept;
  void set_brush_softness(int softness);
  [[nodiscard]] int brush_softness() const noexcept;
  // Historical name retained for callers and tests. This is the Brush tool's
  // Airbrush toggle: while enabled, stationary timer dabs build toward Opacity
  // at the selected Flow rate.
  void set_brush_build_up(bool build_up) noexcept;
  [[nodiscard]] bool brush_build_up() const noexcept;
  void set_mixer_wet(int wet) noexcept;
  [[nodiscard]] int mixer_wet() const noexcept;
  void set_mixer_load(int load) noexcept;
  [[nodiscard]] int mixer_load() const noexcept;
  void set_mixer_mix(int mix) noexcept;
  [[nodiscard]] int mixer_mix() const noexcept;
  void set_mixer_flow(int flow) noexcept;
  [[nodiscard]] int mixer_flow() const noexcept;
  void set_mixer_sample_all_layers(bool sample_all_layers) noexcept;
  [[nodiscard]] bool mixer_sample_all_layers() const noexcept;
  // The Brush tool's Mode (core/paint_mode.hpp). Only Brush strokes on pixel layers
  // use it; every other tool and the mask/channel targets paint Normal.
  void set_brush_paint_mode(PaintMode mode) noexcept;
  [[nodiscard]] PaintMode brush_paint_mode() const noexcept;
  // Photoshop-style stroke Smoothing for Brush, Mixer Brush, and Eraser
  // strokes: the percent (0-100) becomes the stabilizer leash radius through
  // stroke_stabilizer_leash_radius(); 0 is exact pass-through.
  void set_brush_smoothing(int percent) noexcept;
  [[nodiscard]] int brush_smoothing() const noexcept;
  void set_brush_smoothing_pulled_string(bool enabled) noexcept;
  [[nodiscard]] bool brush_smoothing_pulled_string() const noexcept;
  void set_brush_smoothing_catch_up(bool enabled) noexcept;
  [[nodiscard]] bool brush_smoothing_catch_up() const noexcept;
  void set_brush_smoothing_catch_up_end(bool enabled) noexcept;
  [[nodiscard]] bool brush_smoothing_catch_up_end() const noexcept;
  void set_brush_smoothing_zoom_adjust(bool enabled) noexcept;
  [[nodiscard]] bool brush_smoothing_zoom_adjust() const noexcept;
  // Bitmap brush tip for Brush, Mixer Brush, Pattern Stamp, and Eraser;
  // null tip = procedural round/soft brush.
  // The id is an opaque library key kept here so the options bar and settings stay in sync.
  void set_brush_tip(std::shared_ptr<const patchy::BrushTip> tip, const QString& tip_id);
  [[nodiscard]] const QString& brush_tip_id() const noexcept;
  [[nodiscard]] bool has_brush_tip() const noexcept;
  // Procedural footprint painted while no bitmap tip is set (Brush, Eraser). A hard,
  // unrotated Square snaps to the pixel grid; see square_brush_coverage in core/pixel_tools.
  void set_brush_shape(patchy::BrushShape shape);
  [[nodiscard]] patchy::BrushShape brush_shape() const noexcept;
  // Per-dab tip dynamics + static tip shape, applied per tip by MainWindow (bitmap tips read
  // them from the library entry; the Round brush carries session-only values). Dynamics only
  // affect Brush strokes: erase strokes strip them, and a dynamics-active Round brush stamps
  // through a synthesized disc tip since the capsule renderer has no dab loop.
  void set_brush_dynamics(const patchy::BrushDynamics& dynamics) noexcept;
  [[nodiscard]] const patchy::BrushDynamics& brush_dynamics() const noexcept;
  // Refreshes the cursor and the outline when the shape changes: both draw the tip turned.
  void set_brush_base_shape(double angle_degrees, int roundness);
  [[nodiscard]] double brush_base_angle_degrees() const noexcept;
  // True when turning the tip's static angle changes what the active tool paints: a sampled
  // tip or the Square for the tip-stamping tools, a Round brush flattened below 99% roundness
  // for every tool whose strokes take the tip shape, or the Brush with dynamics on (roundness
  // jitter flattens dabs along the angle). A plain round tip has no direction, so Left and
  // Right keep nudging the layer with it (GitHub issue 708).
  [[nodiscard]] bool brush_tip_has_direction() const noexcept;
  [[nodiscard]] int brush_base_roundness() const noexcept;
  // UI-test hook: fixes the per-stroke dynamics RNG seed so stroke artifacts are reproducible.
  void set_brush_dynamics_test_seed(std::optional<quint32> seed) noexcept;
  void set_gradient_method(GradientMethod method) noexcept;
  [[nodiscard]] GradientMethod gradient_method() const noexcept;
  // Pixels paints the active layer; FillLayer routes a released drag on a layer's
  // content to gradient_fill_drawn_callback_ (mask, channel and Quick Mask targets
  // keep painting), and its preview covers the canvas.
  void set_gradient_tool_mode(GradientToolMode mode) noexcept;
  [[nodiscard]] GradientToolMode gradient_tool_mode() const noexcept;
  void set_gradient_fill_drawn_callback(std::function<void(QPoint, QPoint)> callback);
  // On-canvas handles of the active Gradient Fill layer or single-fill gradient shape while the
  // Gradient tool is active, or under another tool while set_gradient_handles_forced asks for
  // them (GitHub issues 663 and 694; canvas_widget_gradient_handles.cpp): the line's
  // start and end, the color stops on one side, the opacity stops on the other, and the
  // midpoints between them. A drag previews through the edit callback (Preview, then Commit
  // with its undo name, or Cancel); `serial` names the drag so a stale call is ignored.
  // AlphaLine is the opacity side of the line (where the opacity stops sit): a click there adds
  // an opacity stop, where the line and its color side add a color stop.
  enum class GradientHandlePartKind {
    None,
    Start,
    End,
    Line,
    ColorStop,
    AlphaStop,
    ColorMidpoint,
    AlphaMidpoint,
    AlphaLine
  };
  struct GradientHandlePart {
    GradientHandlePartKind kind{GradientHandlePartKind::None};
    int index{-1};

    friend bool operator==(const GradientHandlePart&, const GradientHandlePart&) = default;
  };
  using GradientFillEditCallback =
      std::function<void(LayerId, const LayerStyleGradient&, GradientFillEditPhase, std::uint64_t serial,
                         const QString& undo_label, GradientHandleTarget target)>;
  void set_gradient_fill_edit_callback(GradientFillEditCallback callback);
  // The Shape Appearance window's "Show handles" boxes (GitHub issue 694): while set, the
  // handles also show and edit under the other tools (not the view tools, the Eyedropper,
  // the Ruler, the Artboard tool or the Crop tools, which own every press). A press on a
  // handle part edits the gradient; any other press is the tool's own. `preferred` is the
  // gradient they edit when the shape's fill and stroke are both gradients; with only one,
  // that one. The Gradient tool itself always edits the fill. A change under another tool
  // cancels a handle drag.
  void set_gradient_handles_forced(bool forced, GradientHandleTarget preferred = GradientHandleTarget::Fill);
  [[nodiscard]] bool gradient_handles_forced() const noexcept { return gradient_handles_forced_; }
  [[nodiscard]] GradientHandleTarget gradient_handles_preferred_target() const noexcept {
    return gradient_handles_preferred_;
  }
  // The shape tools' bounding-box handles (canvas_widget_shape_resize.cpp, GitHub issues 690
  // and 716). The box is the document rect of what the options-bar W / H fields size: the
  // active shape layer's path or its components Path Select picked in Shape mode, the picked
  // components of the work path or the active saved path in Path mode, or the pending pixel
  // shape in Pixels mode. Empty when no handles show. A handle resizes; a drag that starts
  // just outside a corner turns the shape about the box's center. The callback gets the box
  // before the drag and the box now, or the angle; MainWindow scales or turns the shape
  // (docs/vector-tools-shape-handles.md). A pending pixel shape is edited by the canvas itself.
  [[nodiscard]] std::optional<QRectF> shape_resize_box_rect() const;
  // The box's angle in degrees, clockwise: a rotate drag's angle while it lasts, a pending
  // pixel shape's own angle, else 0 (a shape layer's and a path's box is always upright).
  [[nodiscard]] double shape_resize_box_angle() const;
  using ShapeResizeCallback = std::function<void(const ShapeBoxEdit&, ShapeResizePhase, std::uint64_t serial)>;
  void set_shape_resize_callback(ShapeResizeCallback callback);
  // The two drag points a live Polygon or Line shows in place of that box (GitHub #690
  // follow-up, canvas_widget_shape_points.cpp): the two points of the drag that drew it. A
  // polygon has its center (a drag moves it) and its first vertex (a drag sets size and
  // angle), a line its two ends. Empty when the box shows or nothing does. The callback
  // gets the component's parameters now; MainWindow regenerates the shape from them, so it
  // stays live (docs/vector-tools-shape-handles.md, "Drag points on a live Polygon and Line").
  enum class ShapePointsKind { Polygon, Line };
  struct ShapeLivePoints {
    ShapePointsKind kind{ShapePointsKind::Polygon};
    LayerId layer_id{0};
    patchy::LiveShapeParams params;  // the live component the points edit
    int shape_group{0};              // its shape group in the layer's path (unset during a drag)
    QPointF first;                   // document: a polygon's center, a line's start
    QPointF second;                  // document: a polygon's first vertex, a line's end
  };
  [[nodiscard]] std::optional<ShapeLivePoints> shape_live_points() const;
  // The outline the shape drag in progress previews, in widget coordinates: the geometry its
  // release commits, a Polygon's rounded corners included (GitHub #798). Empty when no shape
  // is being dragged out.
  [[nodiscard]] QPainterPath shape_drag_preview_outline() const;
  // Whether that drag draws its outline in the path accent over the previewed fill: a new
  // Polygon in Shape mode, which shows the same outline once it is drawn and while its
  // vertex point is dragged (GitHub #815). It hides with the target path (View > Show >
  // Target Path, View > Extras).
  [[nodiscard]] bool shape_drag_fill_shows_outline() const;
  using ShapePointCallback =
      std::function<void(LayerId, const patchy::LiveShapeParams& to, ShapeResizePhase, std::uint64_t serial)>;
  void set_shape_point_callback(ShapePointCallback callback);
  // A double-click on a color stop: MainWindow opens the color picker for that stop.
  void set_gradient_fill_stop_color_requested_callback(
      std::function<void(LayerId, int, GradientHandleTarget)> callback);
  // The gradient the handles show (document space), when they are shown: the layer's own, or
  // the drag's while one is live.
  struct GradientFillHandles {
    LayerId layer_id{0};
    LayerStyleGradient gradient;
    Rect bounds;
    GradientFillLine line;
    GradientHandleTarget target{GradientHandleTarget::Fill};
  };
  [[nodiscard]] std::optional<GradientFillHandles> gradient_fill_handles() const;
  // A Gradient Fill handle edit's live preview at the view's resolution (GitHub #714): the
  // fill is rendered for the document area on screen at the display's composite level and
  // composited from the preview-scaled document, so a preview costs what the view shows
  // however large the document is, and the document is not touched until the commit. False,
  // with nothing shown, when the layer or the view cannot take it (a path, layer bounds the
  // draft does not cover, a small or 16/32-bit document, a mask or channel view): the caller
  // previews through the document instead.
  bool show_gradient_fill_view_preview(LayerId layer_id, const LayerStyleGradient& gradient, Rect gradient_bounds);
  // For the commit that follows, right before its document_changed(): shows `gradient` once
  // more and keeps that frame on screen until the recomposite of the committed document
  // lands, instead of the frame from before the edit.
  void hold_gradient_fill_view_preview(LayerId layer_id, const LayerStyleGradient& gradient, Rect gradient_bounds);
  // Whether the Gradient tool's drag in progress is shown through the composite (its
  // layer's effects, opacity and blend mode, the layers above) instead of the painted
  // overlay (GitHub #714 follow-up, docs/gradients-fill-handles-drag-preview.md "Drag preview").
  [[nodiscard]] bool gradient_drag_view_preview_shown() const noexcept;
  void clear_gradient_fill_view_preview();
  [[nodiscard]] bool gradient_fill_view_preview_shown() const noexcept;
  // A commit the host bakes in the background (GitHub #714 follow-up,
  // docs/gradients-fill-handles.md "Release without a pause"): the document still holds the
  // layer from before, so until finish_gradient_fill_pending_commit the canvas shows
  // `gradient` at view resolution and draws the handles on it, and a press on a handle edits
  // from it at once. False, with nothing kept, when the view preview cannot show it: the
  // host then commits on the spot.
  bool begin_gradient_fill_pending_commit(LayerId layer_id, const LayerStyleGradient& gradient, Rect gradient_bounds);
  // The same for a Gradient Fill layer that does not exist yet: the Fill Layer drag's held
  // preview stays up, and the next press asks the host to finish first (the flush callback),
  // so the press finds the layer and its handles.
  void begin_gradient_fill_pending_new_layer();
  // The host has written the pending commit to the document and notified the canvas
  // (`landed`), or dropped it.
  void finish_gradient_fill_pending_commit(bool landed);
  [[nodiscard]] bool gradient_fill_commit_pending() const noexcept;
  // Asks the host to finish its pending commit now, waiting for the bake.
  void set_gradient_fill_pending_flush_callback(std::function<void()> callback);
  // Whether the preview of a Fill Layer mode drag is still up after its release (GitHub #714
  // follow-up): it stays until the composite with the new or redrawn Gradient Fill layer is
  // on screen, so the picture from before the drag never shows in between.
  [[nodiscard]] bool gradient_fill_drag_hold_shown() const noexcept;
  // Off, every preview goes through the document as before GitHub #714 (the timing test
  // compares the two; PATCHY_GRADIENT_VIEW_PREVIEW=0 turns it off for a session).
  void set_gradient_fill_view_preview_enabled_for_testing(bool enabled) noexcept;
  [[nodiscard]] bool gradient_fill_view_preview_enabled_for_testing() const noexcept {
    return gradient_view_preview_enabled_;
  }
  // Where a part is drawn in widget coordinates, and the part a widget point hits.
  [[nodiscard]] std::optional<QPointF> gradient_fill_handle_widget_position(GradientHandlePart part) const;
  [[nodiscard]] GradientHandlePart gradient_fill_handle_part_at(QPointF widget_point) const;
  // The part a left press would edit: none with Ctrl, Alt or Meta held, which are the tool's.
  [[nodiscard]] GradientHandlePart gradient_fill_handle_press_part_at(QPointF widget_point,
                                                                     Qt::KeyboardModifiers modifiers) const;
  // The cursor the handles show (GitHub issue 663 follow-up): Move over an end (and while
  // the line drags the gradient), AddStop over the line where a click adds a stop,
  // AlongLine over a stop or midpoint, DeleteStop while a dragged stop would be deleted,
  // None when the tool's own cursor shows.
  enum class GradientHandleCursor { None, Move, AddStop, AlongLine, DeleteStop };
  [[nodiscard]] GradientHandleCursor gradient_handle_cursor() const noexcept;
  // The stop a click selected (ColorStop or AlphaStop with its index), while it is still on
  // the active fill; Delete or Backspace removes it.
  [[nodiscard]] std::optional<GradientHandlePart> gradient_fill_selected_stop() const;
  // The status-bar hint and the tooltip a part shows on hover.
  [[nodiscard]] QString gradient_fill_handle_hint(GradientHandlePart part) const;
  [[nodiscard]] QString gradient_fill_handle_tooltip(GradientHandlePart part) const;
  // An opacity midpoint between two stops of the same opacity changes nothing yet, so it
  // is drawn dimmed (still draggable). Color midpoints never are.
  [[nodiscard]] bool gradient_fill_midpoint_dimmed(GradientHandlePart part) const;
  // The opacity popup (GitHub issue 663, fourth follow-up): opened on an opacity stop it edits
  // that stop; on a color stop ("Opacity Here...") it edits the opacity stop at that location,
  // or inserts one there on commit. Live preview; Enter or a click away commits one undo
  // step, Esc restores. False when the part cannot take it (nothing opened).
  bool open_gradient_opacity_popup(GradientHandlePart part);
  [[nodiscard]] QWidget* gradient_opacity_popup() const;
  void set_gradient_reverse(bool reverse) noexcept;
  [[nodiscard]] bool gradient_reverse() const noexcept;
  void set_gradient_opacity(int opacity) noexcept;
  [[nodiscard]] int gradient_opacity() const noexcept;
  // The Gradient tool's gradient (GitHub issue 663, one gradient editor): a two-track
  // definition (color stops with live Foreground/Background kinds and 32-bit Intensity,
  // opacity stops, midpoints, smoothness, Solid or Noise), or nullopt for the default
  // Foreground to Background. resolved_gradient() is what draws: the kinds take the current
  // colors and Intensity.
  void set_gradient_definition(std::optional<GradientDefinition> definition);
  [[nodiscard]] const std::optional<GradientDefinition>& gradient_definition() const noexcept;
  [[nodiscard]] GradientDefinition effective_gradient_definition() const;
  [[nodiscard]] LayerStyleGradient resolved_gradient() const;
  // The default Foreground to Background, resolved (Edit Gradient Stops' Reset to FG/BG).
  [[nodiscard]] LayerStyleGradient default_resolved_gradient() const;
  // The same gradient as flat stops (previews, swatches, scripts and tools/gradientStops for
  // older builds); setting flat stops converts them (gradient_from_tool_stops).
  void set_gradient_stops(std::optional<std::vector<GradientStop>> stops);
  [[nodiscard]] std::optional<std::vector<GradientStop>> gradient_stops() const;
  [[nodiscard]] std::vector<GradientStop> effective_gradient_stops() const;
  void set_clone_aligned(bool aligned) noexcept;
  [[nodiscard]] bool clone_aligned() const noexcept;
  // Clone source settings (GitHub issue 424, docs/healing.md "Clone source settings").
  // Each canvas keeps kCloneSourceSlotCount sources; the active one is what Alt-click
  // sets and strokes sample. Clone and the Healing Brush share them; the scale, rotation
  // and flips apply to the Clone Stamp only.
  static constexpr int kCloneSourceSlotCount = 4;
  struct CloneSourceSlot {
    bool set{false};
    QPoint point{};
    // Source minus destination. Fixed for later strokes once set while Aligned.
    QPoint offset{};
    bool offset_set{false};
    patchy::CloneSourceTransform transform{};
  };
  [[nodiscard]] int clone_source_slot() const noexcept { return clone_source_slot_; }
  void set_clone_source_slot(int slot);
  // The active slot's state (live), or another slot's as last stored.
  [[nodiscard]] CloneSourceSlot clone_source_slot_state(int slot) const;
  // Alt-click's source pick, also for scripts and tests: ignored outside the document.
  void set_clone_source(QPoint point);
  // Turns the active slot's source off (Alt-click outside the document); a press asks for
  // a source again.
  void clear_clone_source();
  // Fixes the active source's offset for the next strokes (they keep it while Aligned).
  void set_clone_source_offset(QPoint offset);
  void set_clone_source_transform(const patchy::CloneSourceTransform& transform);
  [[nodiscard]] patchy::CloneSourceTransform clone_source_transform() const noexcept {
    return clone_source_transform_;
  }
  // The source preview under the brush while hovering (Clone and Healing).
  void set_clone_overlay_shown(bool shown);
  [[nodiscard]] bool clone_overlay_shown() const noexcept { return clone_overlay_shown_; }
  void set_clone_overlay_opacity(int percent);
  [[nodiscard]] int clone_overlay_opacity() const noexcept { return clone_overlay_opacity_; }
  // The Brush tool's live dab preview under the pointer (GitHub issue 517).
  void set_brush_overlay_shown(bool shown);
  [[nodiscard]] bool brush_overlay_shown() const noexcept { return brush_overlay_shown_; }
  void set_brush_overlay_opacity(int percent);
  [[nodiscard]] int brush_overlay_opacity() const noexcept { return brush_overlay_opacity_; }
  // The Brush tool's outline cursor (GitHub issue 517 follow-up): off leaves a plain crosshair.
  void set_brush_outline_shown(bool shown);
  [[nodiscard]] bool brush_outline_shown() const noexcept { return brush_outline_shown_; }
  // Runs after any change to the sources, the active slot, an offset or the transform.
  void set_clone_source_changed_callback(std::function<void()> callback) {
    clone_source_changed_callback_ = std::move(callback);
  }
  void set_pattern_stamp_pattern(std::optional<PatternResource> pattern);
  [[nodiscard]] const std::optional<PatternResource>& pattern_stamp_pattern() const noexcept;
  void set_pattern_stamp_aligned(bool aligned) noexcept;
  [[nodiscard]] bool pattern_stamp_aligned() const noexcept;
  void set_healing_diffusion(int diffusion) noexcept;
  [[nodiscard]] int healing_diffusion() const noexcept;
  void set_healing_mode(HealingMode mode) noexcept;
  [[nodiscard]] HealingMode healing_mode() const noexcept;
  // The document point a Clone/Healing stroke samples now, while painting (GitHub
  // issue 380); nullopt between strokes.
  [[nodiscard]] std::optional<QPoint> retouch_source_indicator() const noexcept {
    return retouch_source_indicator_;
  }
  // Clone, Healing, Spot Healing and Patch share one Sample choice (GitHub issue 382):
  // Current Layer, Current & Below or All Layers (the No Adjustments values are not
  // retouch choices and read as their base choice).
  void set_retouch_sample_layers(SampleLayers mode) noexcept;
  [[nodiscard]] SampleLayers retouch_sample_layers() const noexcept;
  // Ignore Adjustment Layers (GitHub issue 383): the Current & Below and All Layers
  // samples leave every adjustment layer out. Current Layer ignores it.
  void set_retouch_ignore_adjustments(bool ignore) noexcept;
  [[nodiscard]] bool retouch_ignore_adjustments() const noexcept;
  // The composite the snapshot renders: the Sample choice, as its No Adjustments
  // variant when Ignore Adjustment Layers is on.
  [[nodiscard]] SampleLayers retouch_effective_sample_layers() const noexcept;
  void set_patch_tool_mode(PatchToolMode mode) noexcept;
  [[nodiscard]] PatchToolMode patch_tool_mode() const noexcept;
  void set_patch_tool_transparent(bool enabled) noexcept;
  [[nodiscard]] bool patch_tool_transparent() const noexcept;
  void set_content_aware_move_mode(ContentAwareMoveMode mode) noexcept;
  [[nodiscard]] ContentAwareMoveMode content_aware_move_mode() const noexcept;
  void set_content_aware_move_destination(ContentAwareMoveDestination destination) noexcept;
  [[nodiscard]] ContentAwareMoveDestination content_aware_move_destination() const noexcept;
  // Object Selection (GitHub issue 599 follow-up, tools/contentAwareMoveObjectSelection):
  // a New outline drawn with the tool becomes the object inside it on release.
  void set_content_aware_move_object_selection(bool enabled) noexcept;
  [[nodiscard]] bool content_aware_move_object_selection() const noexcept;
  // Content-Aware Move's edge band for a selection of `bounds`: a quarter of its smaller
  // side, 6 to 48 px. Only that band along the outline takes the new surroundings' tone.
  [[nodiscard]] static int content_aware_move_edge_band(QRect bounds);
  // Red Eye tool (canvas_widget_red_eye.cpp, core/red_eye.hpp): Pupil Size and Darken
  // Amount, 1..100 each.
  void set_red_eye_pupil_size(int percent) noexcept;
  [[nodiscard]] int red_eye_pupil_size() const noexcept;
  void set_red_eye_darken_amount(int percent) noexcept;
  [[nodiscard]] int red_eye_darken_amount() const noexcept;
  // One Red Eye correction on the active pixel layer: around `point` (a click) or inside
  // `box` (a drag), in document pixels, with the given Pupil Size and Darken Amount. One undo
  // step unless `record_history` is false (a script run's own snapshot covers it). Returns
  // the corrected pupil's pixel count (0 when no red was found or the edit was refused;
  // `error` says why).
  struct RedEyeResult {
    std::int64_t pupil_pixels{0};
    QRect changed;
    QString error;
  };
  RedEyeResult apply_red_eye_at(QPoint point, std::optional<QRect> box, int pupil_size, int darken_amount,
                                bool record_history = true);
  // Color Replacement tool (canvas_widget_color_replace.cpp, core/color_replace.hpp; GitHub
  // issue 720): Mode, Limits, Tolerance and Anti-alias, and where the compared color comes from.
  void set_color_replace_options(const patchy::ColorReplaceOptions& options) noexcept;
  [[nodiscard]] const patchy::ColorReplaceOptions& color_replace_options() const noexcept;
  void set_color_replace_sampling(patchy::ColorReplaceSampling sampling) noexcept;
  [[nodiscard]] patchy::ColorReplaceSampling color_replace_sampling() const noexcept;
  // The tool for scripts: one stroke through `points` (document pixels) with a round tip on
  // the active pixel layer, honoring the selection. Records no undo step (a script run's own
  // snapshot covers it). `ok` is false with `error` when the edit was refused; `changed` is
  // empty when no pixel matched.
  using ColorReplaceScriptStroke = patchy::ui::ColorReplaceScriptStroke;
  struct ColorReplaceResult {
    bool ok{false};
    QRect changed;
    QString error;
  };
  ColorReplaceResult apply_color_replace_stroke(const ColorReplaceScriptStroke& stroke);
  // Background Eraser (canvas_widget_erasers.cpp, core/background_eraser.hpp; GitHub issue
  // 727): Limits and Tolerance, and where the compared color comes from. It shares the Color
  // Replacement tool's stroke (color_match_brush_segment).
  void set_background_eraser_options(const patchy::BackgroundEraserOptions& options) noexcept;
  [[nodiscard]] const patchy::BackgroundEraserOptions& background_eraser_options() const noexcept;
  void set_background_eraser_sampling(patchy::ColorMatchSampling sampling) noexcept;
  [[nodiscard]] patchy::ColorMatchSampling background_eraser_sampling() const noexcept;
  // The two erasers for scripts, on the active pixel layer, honoring the selection and the
  // layer's transparency lock. They record no undo step (a script run's own snapshot covers
  // it). `ok` is false with `error` when the edit was refused; `changed` is empty when no
  // pixel was erased.
  using BackgroundEraserScriptStroke = patchy::ui::BackgroundEraserScriptStroke;
  using EraserToolResult = ColorReplaceResult;
  EraserToolResult apply_background_eraser_stroke(const BackgroundEraserScriptStroke& stroke);
  // Magic Eraser (canvas_widget_erasers.cpp, core magic_erase; GitHub issue 727).
  using MagicEraserOptions = patchy::ui::MagicEraserOptions;
  void set_magic_eraser_options(const MagicEraserOptions& options) noexcept;
  [[nodiscard]] const MagicEraserOptions& magic_eraser_options() const noexcept;
  // `background` is the color a transparency-locked layer is erased to (a script's own, so
  // the result never depends on the artist's swatches).
  EraserToolResult apply_magic_eraser(QPoint document_point, const MagicEraserOptions& options,
                                      const QColor& background);
  void set_local_adjustment_strength(int strength) noexcept;
  [[nodiscard]] int local_adjustment_strength() const noexcept;
  // Smudge's own Strength, 0..100 (GitHub issue 675); Smudge ignores the brush Opacity.
  void set_smudge_strength(int strength) noexcept;
  [[nodiscard]] int smudge_strength() const noexcept;
  void set_local_tone_range(LocalToneRange range) noexcept;
  [[nodiscard]] LocalToneRange local_tone_range() const noexcept;
  void set_local_protect_tones(bool enabled) noexcept;
  [[nodiscard]] bool local_protect_tones() const noexcept;
  void set_sponge_mode(SpongeMode mode) noexcept;
  [[nodiscard]] SpongeMode sponge_mode() const noexcept;
  void set_sponge_vibrance(bool enabled) noexcept;
  [[nodiscard]] bool sponge_vibrance() const noexcept;
  // Eyedropper options (GitHub issue 151), shared by the paint tools' Alt
  // eyedropper as in Photoshop: the side of the averaged square in document
  // pixels (1 = Point Sample; Photoshop's 3, 5, 11, 31, 51 and 101), and
  // which layers a pick reads (Sample; GitHub issue 321 added Current & Below
  // and the No Adjustments choices).
  void set_eyedropper_sample_size(int size) noexcept;
  [[nodiscard]] int eyedropper_sample_size() const noexcept;
  void set_eyedropper_sample_layers(SampleLayers mode) noexcept;
  [[nodiscard]] SampleLayers eyedropper_sample_layers() const noexcept;
  // The Eyedropper's Sets option: which color a click sets. Alt inverts it for
  // that click, as Alt inverts the Zoom tool's direction (GitHub issue 151).
  void set_eyedropper_picks_background(bool background);
  [[nodiscard]] bool eyedropper_picks_background() const noexcept;
  [[nodiscard]] bool eyedropper_target_is_background(Qt::KeyboardModifiers modifiers) const noexcept;
  // The Pick tool's sample-square outline at the pointer in widget coordinates
  // (GitHub issue 319), or nothing when it is hidden: Point Sample, a square under
  // kEyedropperSampleOutlineMinScreenPixels on screen, or the pointer off the document.
  [[nodiscard]] std::optional<QRect> eyedropper_sample_outline_widget_rect() const;
  // The sample loupe while a pick is held (GitHub issue 320; the options bar's
  // "Show Sample Ring", on by default): the Pick tool and the paint tools' Alt
  // eyedropper. Its painted area in widget coordinates, or nothing when hidden.
  void set_eyedropper_show_sample_ring(bool enabled);
  [[nodiscard]] bool eyedropper_show_sample_ring() const noexcept;
  [[nodiscard]] std::optional<QRect> sample_loupe_widget_rect() const;
  // The loupe's two arcs: the live sample and the target color when the press began.
  [[nodiscard]] std::optional<std::pair<QColor, QColor>> sample_loupe_colors() const;
  void set_pen_input_settings(PenInputSettings settings) noexcept;
  [[nodiscard]] const PenInputSettings& pen_input_settings() const noexcept;
  [[nodiscard]] std::optional<PenInputSample> last_pen_input_sample() const;
  void set_wand_tolerance(int tolerance);
  [[nodiscard]] int wand_tolerance() const noexcept;
  void set_wand_contiguous(bool enabled) noexcept;
  [[nodiscard]] bool wand_contiguous() const noexcept;
  void set_wand_sample_all_layers(bool enabled) noexcept;
  // The Magic Wand's Sample (GitHub issue 435): odd side 1 (Point Sample) to 101, its own
  // setting, separate from the Pick tool's Size.
  void set_wand_sample_size(int size) noexcept;
  [[nodiscard]] int wand_sample_size() const noexcept;
  [[nodiscard]] bool wand_sample_all_layers() const noexcept;
  void set_quick_select_size(int size);
  [[nodiscard]] int quick_select_size() const noexcept;
  void set_quick_select_sample_all_layers(bool enabled) noexcept;
  [[nodiscard]] bool quick_select_sample_all_layers() const noexcept;
  void set_object_select_sample_all_layers(bool enabled) noexcept;
  [[nodiscard]] bool object_select_sample_all_layers() const noexcept;
  // Encoder runs the Object Selection tool has started (tests check the embedding is reused).
  [[nodiscard]] int object_select_encodes_started() const noexcept;
  // Combines an automatic-selection coverage mask (document coordinates, Grayscale8) with
  // the selection as one undo entry. `operation` is the plain boolean (Replace, Add,
  // Subtract, Intersect); the current Feather applies, and Anti-alias off thresholds the
  // mask at 50%. Used by Select > Subject, Object Selection and the script API.
  // `grow_pixels` > 0 thresholds the mask at 50% and grows it that far, as Select > Modify >
  // Expand does, before the Feather (Content-Aware Move's Object Selection).
  void apply_automatic_selection_mask(QRect bounds, QImage alpha, SelectionMode operation, QString history_label,
                                      int grow_pixels = 0);
  // Combines a coverage mask (document coordinates, Grayscale8) with the selection by the
  // plain boolean as one undo entry, exactly as given: no Feather, no Anti-alias threshold
  // (Select > Color Range, docs/color-range.md). An empty mask selects nothing.
  void apply_selection_mask(QRect bounds, QImage alpha, SelectionMode operation, QString history_label);
  // Select Object (selection right-click menu): the selection's bounding box as one Object
  // Selection box prompt; the object found replaces the selection. False on failure.
  bool select_object_in_selection();
  // What automatic selection analyzes (docs/ai-selection.md): the merged document with
  // `sample_all_layers`, otherwise the active layer rendered alone
  // (automatic_selection_layer_image). Null with `error` set when there is nothing to sample.
  [[nodiscard]] QImage automatic_selection_source(bool sample_all_layers, QString* error);
  void set_quick_select_enhance_edge(bool enabled) noexcept;
  [[nodiscard]] bool quick_select_enhance_edge() const noexcept;
  // Selection Brush (GitHub issue 801, docs/selection-brush.md): its own Size in document
  // pixels, Hardness and Opacity in percent, and the tint for the resulting selection.
  void set_selection_brush_size(int size);
  [[nodiscard]] int selection_brush_size() const noexcept;
  void set_selection_brush_hardness(int percent);
  [[nodiscard]] int selection_brush_hardness() const noexcept;
  void set_selection_brush_opacity(int percent);
  [[nodiscard]] int selection_brush_opacity() const noexcept;
  void set_selection_brush_overlay(QColor color, int opacity_percent);
  [[nodiscard]] QColor selection_brush_overlay_color() const noexcept;
  [[nodiscard]] int selection_brush_overlay_opacity() const noexcept;
  // True while a Selection Brush stroke is being painted (its overlay shows).
  [[nodiscard]] bool selection_brush_stroke_active() const noexcept;
  // Allocated overlay tile pixels, including the committed selection.
  [[nodiscard]] std::int64_t selection_brush_overlay_pixels() const noexcept;
  // Whole overlay tiles built so far, and tile rows a stroke's moves redrew in place.
  [[nodiscard]] int selection_brush_tile_builds_for_testing() const noexcept { return selection_brush_tile_builds_; }
  [[nodiscard]] int selection_brush_tile_patches_for_testing() const noexcept {
    return selection_brush_tile_patches_;
  }
  // Drops the overlay tiles, so the next paint builds each from the selection and the stroke.
  void clear_selection_brush_tiles_for_testing() { selection_brush_tiles_.clear(); }
  // The live marching ants of a stroke (GitHub issue 834 follow-up): the selection the stroke
  // makes so far, as its ants show it (folded up to the last retrace), the retraces finished
  // on the worker, and the stroke plane's rect (it follows the stroke, never the canvas).
  [[nodiscard]] QRegion selection_brush_live_region_for_testing() const { return selection_brush_live_region_; }
  [[nodiscard]] int selection_brush_live_traces_for_testing() const noexcept { return selection_brush_live_traces_; }
  [[nodiscard]] bool selection_brush_live_outline_shown_for_testing() const noexcept {
    return selection_brushing_ && selection_brush_live_paths_valid_;
  }
  // The live outline shows everything painted so far: no job runs and nothing waits for one.
  [[nodiscard]] bool selection_brush_live_outline_settled_for_testing() const noexcept {
    return selection_brushing_ && selection_brush_live_paths_valid_ && !selection_brush_live_in_flight_ &&
           selection_brush_live_pending_.isEmpty();
  }
  [[nodiscard]] QRect selection_brush_stroke_plane_for_testing() const;
  // A release's outline trace still runs on its worker (the ants on screen are the bridge), and
  // the traces such jobs installed so far.
  [[nodiscard]] bool selection_outline_tracing_for_testing() const noexcept { return selection_outline_tracing_; }
  [[nodiscard]] int selection_outline_background_traces_for_testing() const noexcept {
    return selection_outline_background_traces_;
  }
  // Magnetic Lasso options (Photoshop parity): Width = edge search diameter in document px,
  // Edge Contrast = minimum gradient percentage that counts as an edge, Frequency = how
  // eagerly anchors drop while tracing.
  void set_magnetic_lasso_width(int width) noexcept;
  [[nodiscard]] int magnetic_lasso_width() const noexcept;
  void set_magnetic_lasso_edge_contrast(int contrast) noexcept;
  [[nodiscard]] int magnetic_lasso_edge_contrast() const noexcept;
  void set_magnetic_lasso_frequency(int frequency) noexcept;
  [[nodiscard]] int magnetic_lasso_frequency() const noexcept;
  // Live trace state (used by tests and the cancel sites).
  [[nodiscard]] bool magnetic_lasso_active() const noexcept;
  [[nodiscard]] int magnetic_lasso_anchor_count() const noexcept;
  void cancel_magnetic_lasso();
  // Polygonal Lasso session state (used by tests and the cancel sites). The Lasso's
  // Alt-release switch runs the same session, so these report it too.
  [[nodiscard]] bool polygon_lasso_active() const noexcept;
  [[nodiscard]] int polygon_lasso_vertex_count() const noexcept;
  [[nodiscard]] QPolygon polygon_lasso_outline() const;  // placed outline, no rubber band
  [[nodiscard]] QPoint polygon_lasso_rubber_band_end() const noexcept;
  void cancel_polygon_lasso();
  void set_show_transform_controls(bool enabled) noexcept;
  [[nodiscard]] bool show_transform_controls() const noexcept;
  // A newly opened document keeps the Move tool's transform box hidden until the user
  // picks a layer, takes the Move tool, or starts a move or transform (GitHub issue 785):
  // the box framed the layer that happens to be active and covered the image. The host
  // hides it for each new document; the canvas shows it again by itself (a Move press, a
  // changed layer selection, a tool change, a nudge, a transform session) and the host
  // calls show_ for picks that change nothing here (a click on the already selected row).
  // The active layer is untouched: drags, Free Transform and painting work as always.
  void hide_move_transform_box_until_layer_pick();
  void show_move_transform_box_for_layer_pick();
  [[nodiscard]] bool move_transform_box_awaits_layer_pick() const noexcept;
  // Live readout beside the pointer during Move and Free Transform drags
  // (Photoshop's "Show Transformation Values"): position of the reference point
  // plus the delta while moving, W x H plus percentages while scaling, the angle
  // plus its delta while rotating. Application preference, pushed in by
  // MainWindow like the Shift-aspect pairing.
  struct DragReadout {
    QStringList lines;         // full text: current values plus the change (status bar)
    QStringList canvas_lines;  // what the on-canvas panel shows: the change only
  };
  [[nodiscard]] std::optional<DragReadout> transform_drag_readout() const;
  // Widget-space panel rect of the readout; empty when nothing is shown.
  [[nodiscard]] QRect drag_readout_widget_rect() const;

  // One axis of a Move-drag snap: which target line the moving set landed on,
  // where it is in document space, and the two extents an alignment guide
  // bridges (docs/alignment.md). Guides draw themselves and grid snaps draw
  // nothing, so only Document / Selection / Layer matches paint a line.
  struct SnapMatch {
    enum class Kind { Guide, Grid, Document, Selection, Layer };
    Kind kind{Kind::Document};
    double position{0.0};   // document coordinate of the matched line
    QRectF source_span{};   // union of the moving rects carrying the matched feature
    QRectF target_span{};   // the matched layer rect, selection rect, or document rect
  };
  struct MoveSnapResult {
    QPoint delta{};
    std::optional<SnapMatch> x{};
    std::optional<SnapMatch> y{};
  };
  // The same result for source rects that need not sit on whole pixels (the
  // shapes of a Path Select drag).
  struct RectSnapResult {
    QPointF delta{};
    std::optional<SnapMatch> x{};
    std::optional<SnapMatch> y{};
  };
  // One snap target line: its document position, the extent it belongs to
  // (for the alignment guide), and what kind of target it is.
  struct SnapCandidate {
    double position{0.0};
    QRectF span{};
    SnapMatch::Kind kind{SnapMatch::Kind::Document};
  };
  // A snapped point and the line that won on each axis (empty where nothing pulled it).
  struct PointSnapResult {
    QPoint point{};
    std::optional<SnapMatch> x{};
    std::optional<SnapMatch> y{};
    // The axis matched through the drawn shape's center, not the point itself (GitHub
    // issue 864 follow-up): the point is set so the center lands on the line.
    bool center_x{false};
    bool center_y{false};
  };
  // The alignment guides currently shown for the live Move drag, whole-shape drag,
  // shape drawing drag or line end drag (x = vertical line, y = horizontal line); both
  // empty outside a snapped drag.
  [[nodiscard]] const std::optional<SnapMatch>& move_snap_match_x() const noexcept { return move_snap_x_; }
  [[nodiscard]] const std::optional<SnapMatch>& move_snap_match_y() const noexcept { return move_snap_y_; }

  // One Align/Distribute unit: a selected root (a folder moves as one block)
  // with the movable leaves under it and the union of their Move rects.
  struct AlignmentUnit {
    LayerId root{};
    std::vector<LayerId> leaf_ids{};
    // The masks the unit carries (collect_moving_mask_ids).
    std::vector<LayerId> mask_ids{};
    Rect bounds{};
  };
  // Units for `root_ids` (normalized through root_drop_layer_ids; empty means
  // the canvas's layer selection with the movable_layer_ids fallbacks). Roots
  // with no movable leaf or no measurable rect are dropped.
  [[nodiscard]] std::vector<AlignmentUnit> alignment_units(const std::vector<LayerId>& root_ids) const;
  // How many units alignment_units(root_ids) would return, without measuring
  // rects (the enable-state refresh calls this on every selection change).
  [[nodiscard]] int alignment_unit_count(const std::vector<LayerId>& root_ids) const;
  struct LayerAlignmentResult {
    int unit_count{0};
    int moved_layers{0};
    QRegion dirty{};
  };
  // Layer > Arrange > Align: lines the units' `edge` up with the reference rect
  // (the selection bounds when one exists and `align_to_canvas` is false, the
  // document when `align_to_canvas` is set or only one unit exists, else the
  // units' union). One "Align Layers" history entry unless `record_history` is
  // false (the script route rides the run's snapshot). Callers repaint `dirty`.
  [[nodiscard]] LayerAlignmentResult align_layers(AlignEdge edge, bool align_to_canvas,
                                                  const std::vector<LayerId>& root_ids,
                                                  bool record_history = true);
  // Layer > Arrange > Distribute over three or more units; see
  // compute_distribute_deltas for the layout rules.
  [[nodiscard]] LayerAlignmentResult distribute_layers(DistributeMode mode, const std::vector<LayerId>& root_ids,
                                                       bool record_history = true);
  void set_show_transform_drag_values(bool enabled) noexcept;
  [[nodiscard]] bool show_transform_drag_values() const noexcept;
  // Numeric Free Transform entries land on whole pixels like Photoshop's "Snap Vector Tools
  // and Transforms to Pixel Grid"; off keeps the typed fraction and resamples sub-pixel.
  void set_snap_transforms_to_pixel_grid(bool enabled) noexcept;
  [[nodiscard]] bool snap_transforms_to_pixel_grid() const noexcept;
  void set_fill_shapes(bool fill_shapes) noexcept;
  [[nodiscard]] bool fill_shapes() const noexcept;
  // The whole Pixels-mode shape style (GitHub issue 716); set_fill_shapes sets only its draw
  // mode, a fill alone or a stroke alone.
  void set_shape_pixel_style(const ShapePixelStyle& style);
  [[nodiscard]] const ShapePixelStyle& shape_pixel_style() const noexcept;
  // Pending pixel shapes (GitHub issue 716; docs/tools.md, "Pending pixel shapes"). With this
  // on (MainWindow turns it on for its canvases; a canvas of its own paints at the release),
  // a Rectangle, Ellipse, Polygon or Custom Shape drawn as pixels stays editable: it shows as
  // a preview of the pixels with the shape's outline and the resize box, the canvas's own
  // settings (style, opacity, softness, radius, sides, the picked shape) keep editing it, and
  // it can be moved and resized. It is painted into the target as one edit by
  // commit_pending_pixel_shape: a press off it, Enter, a tool, mode, target or layer change,
  // and any new edit (begin_edit) do that; Esc and a document swap drop it.
  void set_pixel_shapes_stay_pending(bool pending);
  [[nodiscard]] bool pixel_shapes_stay_pending() const noexcept;
  [[nodiscard]] bool has_pending_pixel_shape() const noexcept;
  // The pending shape's box in document space (edge coordinates), if there is one: the box
  // before its angle turns it about the box's center.
  [[nodiscard]] std::optional<QRectF> pending_pixel_shape_box() const;
  // The pending shape's angle in degrees, clockwise (0 when there is none).
  [[nodiscard]] double pending_pixel_shape_angle() const noexcept;
  // Resizes the pending shape, its top left corner staying put.
  void set_pending_pixel_shape_size(QSize size);
  // Paints the pending shape into the edit target; false when there was none or the target
  // refused the edit (the shape is dropped either way).
  bool commit_pending_pixel_shape();
  void cancel_pending_pixel_shape();
  // Called when a pending shape appears, changes its box or goes away.
  void set_pending_pixel_shape_changed_callback(std::function<void()> callback);
  void set_shape_corner_radius(int radius) noexcept;
  [[nodiscard]] int shape_corner_radius() const noexcept;
  void set_fill_opacity(int opacity) noexcept;
  [[nodiscard]] int fill_opacity() const noexcept;
  void set_fill_softness(int softness) noexcept;
  [[nodiscard]] int fill_softness() const noexcept;
  // Fill tool color tolerance (0..255, the Magic Wand's metric) and Contiguous; the Fill
  // command ignores both (it fills the whole selection).
  void set_fill_tolerance(int tolerance) noexcept;
  [[nodiscard]] int fill_tolerance() const noexcept;
  void set_fill_contiguous(bool enabled) noexcept;
  [[nodiscard]] bool fill_contiguous() const noexcept;
  void set_selection_mode(SelectionMode mode) noexcept;
  [[nodiscard]] SelectionMode selection_mode() const noexcept;
  // Combine mode actually in effect right now, folding in any held Shift/Alt and
  // the "no override without an existing selection" rule (used by the cursor
  // badge and the Options-bar mode buttons).
  [[nodiscard]] SelectionMode effective_selection_mode() const noexcept;
  [[nodiscard]] SelectionMode selection_mode_for_tool(CanvasTool tool) const noexcept;
  void set_selection_mode_for_tool(CanvasTool tool, SelectionMode mode) noexcept;
  [[nodiscard]] SelectionSnapshot capture_selection_snapshot() const;
  void apply_selection_snapshot(const SelectionSnapshot& snapshot);
  // Pins the marching-ants dash phase and stops its animation timer so tests
  // can grab deterministic frames at chosen phases.
  void set_selection_dash_offset_for_testing(int offset);
  // Leaves the committed selection's marching ants out of the frame, so a test can compare
  // what is under them (the Selection Brush tint across a release).
  void set_selection_outline_hidden_for_testing(bool hidden) {
    selection_outline_hidden_for_testing_ = hidden;
    update();
  }
  // Marching-ants outline traces so far (document or device space; GitHub issue 603).
  [[nodiscard]] int selection_outline_trace_count_for_testing() const noexcept { return selection_outline_trace_count_; }
  // Off: selection commits, Quick Mask and its overlay take the reference paths (whole-mask
  // walks), which the fast paths must match byte for byte (docs/selection-tools-regions.md,
  // "Large selections"). Tests and patchy_perf_tests selectionbig compare the two.
  void set_selection_fast_paths_for_testing(bool enabled) noexcept { selection_fast_paths_ = enabled; }
  // The mask or Quick Mask overlay as the canvas would draw it now (null when none shows).
  [[nodiscard]] QImage mask_display_overlay_for_testing() {
    const auto* image = mask_display_overlay_image();
    return image != nullptr ? *image : QImage();
  }
  // Turns off the hard round brush's covered-disk skip (GitHub issue 135) so a test can paint
  // the same stroke both ways and compare the bytes.
  void set_hard_round_skip_enabled_for_testing(bool enabled) noexcept { hard_round_skip_enabled_ = enabled; }
  // Sends the Brush's spaced dabs (Soft, Flow, Airbrush) through core paint_brush_dab one pixel
  // at a time again instead of the banded walk (GitHub issue 677), so a test can paint the same
  // stroke both ways and compare the bytes.
  void set_banded_brush_dabs_enabled_for_testing(bool enabled) noexcept { banded_brush_dabs_enabled_ = enabled; }
  // Off: every spaced Brush dab is painted the moment it is placed, as in 1.30 (GitHub issue 677).
  void set_brush_dab_batching_enabled_for_testing(bool enabled) noexcept { brush_dab_batching_enabled_ = enabled; }
  // Turns off the Clone/Healing stamp's row spans and continued-segment skip (GitHub issue
  // 597) so a test can paint the same stroke both ways and compare the bytes.
  void set_clone_stamp_skip_enabled_for_testing(bool enabled) noexcept { clone_stamp_skip_enabled_ = enabled; }
  // Turns off the mask brush's row spans, covered-disk skip and band workers (GitHub issue
  // 728): every segment then walks its whole bounding box on one thread, as in 1.37, so a test
  // can paint the same stroke both ways and compare the bytes.
  void set_mask_brush_fast_walk_enabled_for_testing(bool enabled) noexcept { mask_brush_fast_walk_enabled_ = enabled; }
  // Turns off the retouch snapshot's reuse of the settled render cache (GitHub #597) so a
  // test can paint the same strokes from a fresh render and compare the bytes.
  void set_retouch_snapshot_cache_reuse_enabled_for_testing(bool enabled) noexcept {
    retouch_snapshot_cache_reuse_enabled_ = enabled;
  }
  // Turns off the lazily filled Clone/Healing source (GitHub #597 follow-up 3): a press
  // then takes the whole source as before, for byte comparisons.
  void set_lazy_clone_source_enabled_for_testing(bool enabled) noexcept { lazy_clone_source_enabled_ = enabled; }
  // Drag move coalescing for tests and timing runs: Default coalesces window-system
  // moves only, AllMoves also posted ones (a test can queue a burst), Off none (the
  // before-the-fix baseline of `patchy_perf_tests textdrag`).
  enum class DragMoveCoalescing { Default, AllMoves, Off };
  void set_drag_move_coalescing_for_testing(DragMoveCoalescing mode) noexcept { drag_move_coalescing_mode_ = mode; }
  [[nodiscard]] QPoint move_drag_delta_for_testing() const noexcept { return move_preview_delta_; }
  [[nodiscard]] QTransform free_transform_preview_delta_for_testing() const { return free_transform_preview_delta(); }
  // Off: a Brush press with Airbrush on starts no build-up timer, so a held stroke builds up
  // only through airbrush_tick_for_testing and a test gets the same paint for the same ticks
  // however many timer events a busy machine would have delivered.
  void set_airbrush_timer_enabled_for_testing(bool enabled) noexcept { airbrush_timer_enabled_ = enabled; }
  // Runs one Airbrush build-up tick, the body of the 50 ms timer. False when no stroke is
  // building up (nothing painted).
  bool airbrush_tick_for_testing() { return run_airbrush_tick(); }
  // Built display mip levels (0 when the chain was dropped), and whether every built
  // level equals one rebuilt from the render cache now (patch_display_mip_cache exactness).
  [[nodiscard]] int display_mip_levels_for_testing() const noexcept;
  [[nodiscard]] bool display_mips_match_rebuild_for_testing() const;
  // Run a selection-changing command (Select All, Deselect, Invert, ...) and push
  // an undo entry for it if the selection actually changed.
  void run_selection_command(QString label, const std::function<void()>& command);
  // Edit > Remove Object: fill the current selection from its surroundings
  // (canvas_widget_spot_healing.cpp). ContentAware is the multi-scale copy
  // fill of core/multiscale_inpaint.hpp (deterministic per variation; falls
  // back to NearestEdge when no clean source patch is in reach). NearestEdge
  // is the selection form of Spot Healing: one shape-derived mirror or shift.
  enum class RemoveObjectMethod { ContentAware, NearestEdge };
  struct RemoveObjectOptions {
    RemoveObjectMethod method{RemoveObjectMethod::ContentAware};
    // NearestEdge: < 0 continues the canvas's own cycle (running again on the
    // same selection walks the geometry-only candidates), >= 0 forces that
    // candidate (wrapping) and becomes the cycle's position. ContentAware:
    // the variation, where 0 (or any negative value) is the default fill and
    // N > 0 is variation N, the same every time (core/multiscale_inpaint.hpp).
    int attempt{-1};
    // ContentAware only: strength of the tone match that follows the fill,
    // 0 (the raw fill, the default) to 100 (the full low-pass
    // replacement).
    int tone_match{0};
    // Extra edge feather in pixels, grown outward from the selection (a
    // gaussian of this sigma over the coverage) on top of the selection's own
    // feather: the fill covers the widened footprint and the soft skirt
    // blends its edge. 0 keeps the selection's coverage as is.
    int feather{0};
    // false runs the pixel-edit prechecks without the history push, for
    // callers that already own an undo snapshot (the script API) or that
    // preview into the layer and push on accept (the Remove Object dialog).
    bool record_history{true};
  };
  struct RemoveObjectResult {
    bool applied{false};
    RemoveObjectMethod method{RemoveObjectMethod::ContentAware};  // the method that ran (fallback included)
    int source_index{0};  // NearestEdge: 1-based candidate that was used
    int source_count{0};  // NearestEdge: candidates available
    int attempt{0};       // ContentAware: the variation that ran (0 = the default fill)
    std::int64_t patches{0};  // ContentAware: source patches searched for
    QString error;  // the refusal (also reported to the status bar) when !applied
  };
  RemoveObjectResult remove_object_in_selection(const RemoveObjectOptions& options);
  // The same run in stages, so a host can keep the UI thread free: prepare
  // (UI thread: the prechecks, the padded coverage, the retouch snapshot),
  // compute (ANY thread: the fill and tone match over the job's own copies,
  // cancellable while it runs; nothing to do for NearestEdge), commit
  // (UI thread: the source map, the history push, the heal write, the
  // status). remove_object_in_selection(options) is the three in turn under
  // the progress overlay. A job's snapshot must be the document as it should
  // look BEFORE the fill: a host that previews into the layer restores the
  // original before preparing the next job.
  struct RemoveObjectJob {
    RemoveObjectOptions options;
    QRect bounds;                     // padded write bounds (selection + ring + feather reach)
    std::vector<std::uint8_t> mask;   // coverage over bounds, 0 on the ring
    QImage snapshot;                  // RGBA8888 retouch snapshot
    bool valid{false};
    QString error;                    // the refusal (also reported to the status bar) when !valid
  };
  struct RemoveObjectComputed {
    bool cancelled{false};
    bool fell_back{false};            // ContentAware found no clean source patch: NearestEdge runs
    QImage filled;                    // ContentAware: the snapshot with the hole filled
    ExemplarInpaintResult inpaint;
  };
  [[nodiscard]] RemoveObjectJob prepare_remove_object(const RemoveObjectOptions& options);
  [[nodiscard]] static RemoveObjectComputed compute_remove_object(const RemoveObjectJob& job,
                                                                  const std::atomic<bool>* cancel,
                                                                  const std::function<void(int)>& progress_percent);
  RemoveObjectResult commit_remove_object(const RemoveObjectJob& job, const RemoveObjectComputed& computed);
  // The historical form: method, attempt, record_history, defaults otherwise.
  RemoveObjectResult remove_object_in_selection(RemoveObjectMethod method = RemoveObjectMethod::ContentAware,
                                                int attempt = -1, bool record_history = true);
  // Set by the host: the Patch tool's Enter with an outline and no drag asks
  // the host to run Remove Object (MainWindow opens its dialog). Without a
  // callback the canvas runs the default fill directly.
  void set_remove_object_requested_callback(std::function<void()> callback);
  // Read-only press-time precheck of begin_edit's pixel-layer branch (8-bit
  // pixel layer, pixel lock, text/smart-object/shape refusals) WITHOUT the
  // history push, for gestures that defer begin_edit to release (Spot Healing,
  // Patch). Reports the same status errors / rasterize prompt when `report`.
  bool can_begin_pixel_edit(bool report);
  void set_marquee_style(MarqueeStyle style) noexcept;
  [[nodiscard]] MarqueeStyle marquee_style() const noexcept;
  void set_marquee_fixed_size(int width, int height) noexcept;
  [[nodiscard]] QSize marquee_fixed_size() const noexcept;
  // Options-bar Style / Width / Height for the Rectangle and Ellipse draw tools
  // (session-only, mirroring the marquee's Normal / Fixed Ratio / Fixed Size).
  void set_shape_style(MarqueeStyle style) noexcept;
  [[nodiscard]] MarqueeStyle shape_style() const noexcept;
  void set_shape_fixed_size(int width, int height) noexcept;
  [[nodiscard]] QSize shape_fixed_size() const noexcept;
  // Shape | Path | Pixels for the Line/Rectangle/Ellipse draw tools. Vector
  // modes route the released drag to vector_shape_drawn_callback_ (falling
  // back to raster while a mask/channel/quick-mask target is being edited).
  void set_vector_tool_mode(VectorToolMode mode) noexcept;
  [[nodiscard]] VectorToolMode vector_tool_mode() const noexcept;
  void set_vector_shape_drawn_callback(
      std::function<void(patchy::LiveShapeKind, QRectF, QPointF, QPointF)> callback);
  // True while a shape drag pressed with Shift commits (GitHub issue 313): the host
  // adds that one shape to the targeted shape layer (Combine: Add) without
  // changing the options-bar Combine setting.
  [[nodiscard]] bool shape_drag_adds_to_shape() const noexcept { return shape_press_adds_to_shape_; }
  // A bare click (no drag) with Rectangle/Ellipse/Polygon/Custom Shape in a
  // vector mode asks the host for dimensions instead of committing a
  // degenerate shape (Photoshop's Create <Shape> dialog; the click point is
  // passed in document coordinates).
  void set_shape_create_requested_callback(std::function<void(CanvasTool, QPointF)> callback);
  // A Path Select / Direct Select double-click on the target shape layer's
  // geometry (anchor, segment, or a painted pixel) opens its appearance editor.
  void set_shape_appearance_requested_callback(std::function<void()> callback);
  // Pen tool (canvas_widget_vector_tools.cpp - the tablet-input TU is
  // canvas_widget_pen.cpp): a committed path arrives as one subpath.
  void set_vector_path_committed_callback(
      std::function<void(patchy::VectorPath, bool, VectorPathSource)> callback);
  // A Polygon drag commits its live parameters here when set (GitHub #521), so the
  // polygon keeps its Sides and Star inset; otherwise it arrives as a plain path above.
  void set_polygon_committed_callback(std::function<void(patchy::LiveShapeParams)> callback);
  // Shape-mode drags preview with the shape's ACTUAL appearance (options-bar
  // fill/stroke) instead of the raster-paint preview. Pulled through a
  // callback at draw time so the values can never go stale per canvas.
  struct ShapePreviewAppearance {
    // Document-space paints (Qt::NoBrush = no fill). Texture brushes carry the
    // pattern placement in their transform and get the widget-from-document
    // view composed on top at draw time; ObjectMode gradient brushes span the
    // painted shape's bounds and stay untransformed.
    QBrush fill{Qt::NoBrush};
    bool stroke_enabled{false};
    QBrush stroke{Qt::NoBrush};
    double stroke_width{1.0};
    // The committed stroke's geometry (GitHub issue 125): the preview once drew a
    // centered band with Qt's default bevel join, so a wide stroke jumped inward
    // and its corners changed shape on release.
    VectorStrokeAlignment stroke_alignment{VectorStrokeAlignment::Inside};
    VectorStrokeJoin stroke_join{VectorStrokeJoin::Miter};
    VectorStrokeCap stroke_cap{VectorStrokeCap::Butt};
    double stroke_miter_limit{100.0};
    // Dash lengths and offset in stroke widths (empty: solid), as the stroke stores them.
    std::vector<double> stroke_dashes;
    double stroke_dash_offset{0.0};
    int line_weight{1};
  };
  void set_shape_preview_appearance_callback(
      std::function<std::optional<ShapePreviewAppearance>()> callback);
  // Polygon tool options (sides, star inset percent 0 = plain polygon) and
  // the custom-shape stamp path (unit-box normalized).
  void set_polygon_sides(int sides) noexcept;
  [[nodiscard]] int polygon_sides() const noexcept;
  void set_polygon_star_inset(int percent) noexcept;
  [[nodiscard]] int polygon_star_inset() const noexcept;
  // One radius for every outer corner, document pixels (GitHub #798).
  void set_polygon_corner_radius(int radius) noexcept;
  [[nodiscard]] int polygon_corner_radius() const noexcept;
  // A star's Inner radius (document pixels) and the Left / Right curve of its sides
  // (percent, -100..100), GitHub #820: generator values every point shares.
  void set_polygon_inner_radius(int radius) noexcept;
  [[nodiscard]] int polygon_inner_radius() const noexcept;
  void set_polygon_left_curve(int percent) noexcept;
  [[nodiscard]] int polygon_left_curve() const noexcept;
  void set_polygon_right_curve(int percent) noexcept;
  [[nodiscard]] int polygon_right_curve() const noexcept;
  // Gives `params` (a polygon whose box, Sides, Star inset and angle are set) the tool's
  // curves and both radii, each radius held to what an edit may store.
  void apply_polygon_tool_shaping(patchy::LiveShapeParams& params) const;
  void set_custom_shape_path(std::shared_ptr<const patchy::VectorPath> path);
  [[nodiscard]] const patchy::VectorPath* custom_shape_path() const noexcept;
  // The options-bar W/H link: on, a Custom Shape drag keeps the shape's own
  // proportions, as Shift does.
  void set_custom_shape_keep_proportions(bool keep) noexcept;
  [[nodiscard]] bool custom_shape_keep_proportions() const noexcept;
  [[nodiscard]] bool pen_session_active() const noexcept;
  void commit_pen_path(bool closed);
  void cancel_pen_path();
  // Photoshop's Pen "Auto Add/Delete": off, the Pen only draws (a click on the
  // target path starts a new subpath instead of editing it). The dedicated
  // Add/Delete/Convert anchor tools ignore it.
  void set_pen_auto_add_delete(bool enabled);
  [[nodiscard]] bool pen_auto_add_delete() const noexcept;
  // Right-click menu of the path tools: add/delete/convert the hovered point,
  // delete or deselect the selected points, free-transform the path. Public
  // so tests can open it without the right-button release gesture.
  // Returns false when nothing was shown (no target path, a Pen session, a
  // path transform, or a non-path tool).
  bool show_path_context_menu(QPointF widget_point, QPoint global_position);
  // The canvas right-click menu (a right release within the drag distance of
  // its press): the Move tool's layers-under-the-pointer section, then the
  // host's selection commands when the click landed on the selection; path
  // tools get their own menu above. Public so tests can open it without the
  // gesture. Returns false when nothing was shown.
  bool show_canvas_context_menu(QPoint widget_point, QPoint global_position);
  // Path editing (PathSelect / DirectSelect / Pen add-delete) on the active
  // shape layer's path or the work path.
  [[nodiscard]] bool path_edit_has_selection() const noexcept;
  [[nodiscard]] int path_edit_selected_anchor_count() const noexcept;
  // The arrow tools' hit tests, for tests (GitHub #818). They answer for a shape, a subpath or
  // a segment from the box of its anchors and handles before sampling a curve; `false` turns
  // that off, the reference the same questions must agree with. The counter is the number of
  // segments sampled since the process started. The two questions are what a hover asks on
  // every move: the shape layer a press would pick (0 for none) and the part of the target
  // path under the pointer (0 none, 1 anchor, 2 handle, 3 segment, 4 fill).
  static void set_path_hit_box_rejection_for_testing(bool enabled) noexcept;
  [[nodiscard]] static std::uint64_t path_hit_segments_sampled_for_testing() noexcept;
  [[nodiscard]] LayerId path_pick_layer_for_testing(QPointF widget_point) const;
  [[nodiscard]] int path_hover_target_for_testing(QPointF widget_point) const;
  // The shape groups (components) with a selected anchor on the target path, ascending
  // (GitHub #521: the Properties panel sizes and edits them).
  [[nodiscard]] std::vector<int> path_edit_selected_groups() const;
  // Selects every anchor of `groups` on the target path (whole components, Path Select's
  // selection), replacing the selection.
  void select_path_groups(const std::vector<int>& groups);
  void set_selected_subpaths_combine_op(patchy::PathCombineOp op);
  // Layer > Combine Shapes on two or more selected components of the target path (GitHub #521):
  // the bottom-most keeps its op, every other selected component takes `op`, the layer
  // combine's per-component rule. One undo step named `label`; false with fewer than two.
  bool combine_selected_path_components(patchy::PathCombineOp op, const QString& label);
  // Point and segment commands (GitHub #555; docs/vector-path-edits.md): Break Path at Point,
  // Join End Points, Merge into One Point and Delete Segment, on the target path's Direct Select
  // point selection (Layer > Shape; the path context menu also acts on the point or segment under
  // the pointer). One undo step each; false (nothing done) when the selection does not fit.
  enum class PathPointCommand { BreakAtPoint, JoinEndPoints, MergePoints, DeleteSegment };
  [[nodiscard]] bool path_point_command_available(PathPointCommand command) const;
  // What the command needs, for a disabled entry's tooltip and the status bar.
  [[nodiscard]] static QString path_point_command_requirement(PathPointCommand command);
  bool run_path_point_command(PathPointCommand command);
  // What owns path_edit_target_path() (None when nothing is targetable).
  enum class PathEditTargetKind { None, VectorMask, DocumentPath, TextArea, ShapeLayer, WorkPath };
  [[nodiscard]] PathEditTargetKind path_edit_target_kind() const;
  void clear_path_edit_selection();
  // Appends subpaths to the active layer's vector mask (undo + cache rebake);
  // used by pen commits and shape drags while the VectorMask target is active.
  void add_subpaths_to_vector_mask(std::vector<patchy::PathSubpath> subpaths, const QString& label);
  // Paths-panel targeting: an explicitly selected document path takes
  // precedence over the active shape layer / work-path fallback.
  void set_active_document_path(std::optional<DocumentPathId> id);
  [[nodiscard]] std::optional<DocumentPathId> active_document_path() const noexcept;
  // True while a Paths-panel row is selected: the targeted path's outline then
  // draws with ANY tool (Photoshop's target-path display); anchors and handles
  // still require a path tool.
  void set_panel_path_targeted(bool targeted);
  [[nodiscard]] bool panel_path_targeted() const noexcept;
  // Layers-panel selection, pushed on every selection change: under a path
  // tool the overlay also outlines every selected shape layer's path (hollow
  // anchors), not just the editing target.
  void set_panel_selected_layer_ids(std::vector<LayerId> ids);
  // View > Show > Target Path (Ctrl+Shift+H): false hides the whole path
  // overlay - including under path tools - without touching the targeting.
  void set_target_path_visible(bool visible);
  [[nodiscard]] bool target_path_visible() const noexcept;
  // Invoked when Escape (path tools, nothing else to dismiss) asks to hide the
  // targeted path; MainWindow clears the Paths-panel selection in response.
  void set_path_display_dismiss_callback(std::function<void()> callback);
  // Invoked on Ctrl+Enter while a Paths-panel row is targeted (Photoshop's
  // load-path-as-selection key). Canvas-scoped rather than an app shortcut:
  // the inline text editor owns a window-scoped Ctrl+Return while it exists.
  void set_path_load_selection_callback(std::function<void()> callback);
  // Invoked on Ctrl+Enter when nothing else on the canvas takes it: opens the active text layer
  // for editing. Returns false when the active layer is no text layer.
  void set_edit_text_layer_callback(std::function<bool()> callback);
  // Invoked after any canvas-side path mutation (direct-select edits, path
  // transforms, vector-mask appends) so the Paths panel rows and thumbnails
  // never go stale; the panel's revision-keyed caches keep the refresh cheap.
  void set_path_edited_callback(std::function<void()> callback);
  // Invoked whenever the set of selected anchors changes (clicks, marquees,
  // deletes, prunes); MainWindow refreshes the options-bar selected-point
  // count from it.
  void set_path_selection_changed_callback(std::function<void()> callback);
  // Invoked when a Path/Direct Select press picks another path (GitHub #521): an id targets
  // that saved or work path in the Paths panel, nullopt drops the document-path target so the
  // active layer's own path takes over. Without a callback the canvas retargets itself.
  void set_path_retarget_callback(std::function<void(std::optional<DocumentPathId>)> callback);
  // Invoked when a Delete under the path tools removed the last subpath of one
  // or more shape layers (GitHub issue 315). The path edit's undo entry is still
  // open: MainWindow removes those layers inside it, so one Undo brings each
  // layer back with its path.
  void set_shape_layers_emptied_callback(std::function<void(const std::vector<LayerId>&)> callback);
  // The path the pen/path tools currently edit (panel > vector mask > shape
  // layer > work path); null when nothing is targetable.
  [[nodiscard]] const patchy::VectorPath* path_edit_target_path() const;
  [[nodiscard]] std::optional<patchy::VectorPath> text_area_at(QPoint document_point) const;
  // Text along a path (docs/path-text.md): the open or closed contour whose line passes under
  // the Type tool at this point (the targeted path first, then the topmost visible shape), in
  // document coordinates, with the range from the point to the end of an open contour or once
  // around a closed one. Existing text wins, as for text_area_at.
  [[nodiscard]] std::optional<patchy::TextPathFrame> text_path_at(QPointF document_point) const;
  // What a Type tool press at a document point works on (docs/path-text.md, "The Type tool"). The
  // press, the cursor and MainWindow::add_text_at all ask this one function, so the cursor
  // always names what a click there does. `layer` is the text layer an Edit kind opens.
  enum class TypeToolTargetKind { NewText, NewPathText, NewAreaText, EditText, EditPathText, EditAreaText };
  struct TypeToolTarget {
    TypeToolTargetKind kind{TypeToolTargetKind::NewText};
    Layer* layer{nullptr};
  };
  [[nodiscard]] TypeToolTarget type_tool_target_at(QPoint document_point) const;
  // Whether a Type tool press at the point lands on this text layer: inside an area text's
  // shape, inside other text's bounds, and for text on a path within type_tool_path_reach of
  // its line or on its band of glyphs (never the empty rest of its bounding box).
  [[nodiscard]] bool type_tool_hits_text_layer(const Layer& layer, QPoint document_point) const;
  // How far from a line the Type tool takes it, for paths and for existing path text alike: six
  // screen pixels, never under a pixel and a half of the document.
  [[nodiscard]] double type_tool_path_reach() const;
  [[nodiscard]] const patchy::VectorPath* text_area_edit_target_path() const;
  // Replaces the targeted path (same target rules) and re-rasterizes WITHOUT
  // arming an undo entry: preview dialogs apply through this and own the
  // snapshot. `touched_groups` lose their live-shape annotations; on a merged
  // shape layer each `group_copies` copy joins its source group's paint parts.
  void replace_path_edit_target(patchy::VectorPath path, const std::vector<int>& touched_groups,
                                const std::map<int, int>& group_copies = {});
  // Path free-transform session (Ctrl+T with a path tool active): a box over
  // the targeted path - or the Direct Select anchor subset - that moves,
  // scales, and rotates it, committed as ONE apply_path_edit undo entry.
  // Tool switches commit, document switches cancel (the pen-session rules).
  [[nodiscard]] bool path_transform_active() const noexcept;
  bool begin_path_transform();
  void commit_path_transform();
  void cancel_path_transform();
  // Rounded-corner radius for the rectangular marquee (0 = sharp corners).
  void set_marquee_corner_radius(int pixels) noexcept;
  [[nodiscard]] int marquee_corner_radius() const noexcept;
  void set_selection_feather_radius(int pixels) noexcept;
  [[nodiscard]] int selection_feather_radius() const noexcept;
  void set_selection_antialias(bool enabled) noexcept;
  [[nodiscard]] bool selection_antialias() const noexcept;
  bool begin_free_transform();
  void finish_free_transform();
  void cancel_free_transform();
  [[nodiscard]] bool free_transform_active() const noexcept;
  // Steps inside a pending Free Transform or Warp session (GitHub issue 225): every
  // handle drag, numeric edit, warp preset, and run of arrow-key nudges is one step.
  // Undo restores the geometry before the last step (the session stays open); Redo
  // re-applies it. Both return false when there is nothing to step (or no session).
  // A Free Transform <-> Warp mode switch starts the stack over.
  bool undo_transform_session_step();
  bool redo_transform_session_step();
  [[nodiscard]] int transform_session_undo_step_count() const noexcept;
  [[nodiscard]] int transform_session_redo_step_count() const noexcept;
  // True when a pending Free Transform or Warp session holds anything a cancel
  // would discard (a changed box or cage, or a stage carried over a mode switch).
  [[nodiscard]] bool transform_session_has_changes() const;
  // True while the session transforms a flattened target set (a selected folder
  // or a multi-selection) instead of one layer. Warp refuses such sessions.
  [[nodiscard]] bool free_transform_is_multi_target() const noexcept;
  // True while a single-layer session transforms the selected pixels only (GitHub
  // issue 399): the selection was lifted out of the layer, the commit composites the
  // transformed pixels back and the selection follows. Warp refuses such sessions.
  [[nodiscard]] bool free_transform_floats_selection() const noexcept;
  // Select > Transform Selection (GitHub issue 323): a Free Transform session on the
  // selection outline itself. The box frames the selection; drags, modes, the options
  // bar and session steps work as for layers, the marching ants follow the box, and the
  // commit resamples the selection mask (soft edges stay soft) as one selection history
  // entry. Pixels are never touched. Refused without a selection or in Quick Mask.
  bool begin_transform_selection();
  [[nodiscard]] bool free_transform_targets_selection() const noexcept;
  // Turns the open Free Transform box by `degrees` about its reference point, or mirrors
  // it across its own vertical (horizontal = true) or horizontal axis: one session step
  // each, through the options-bar path. False without a Free Transform session.
  bool rotate_free_transform_session(double degrees);
  bool flip_free_transform_session(bool horizontal);
  // Reset Rotation and Skew in the open Free Transform box, one session step each
  // (docs/free-transform-reset.md, "Inside a Free Transform").
  // The layer the box holds whole and alone; nullopt for several layers or a folder, the
  // selected pixels, Transform Selection, and a box over a pending warp.
  [[nodiscard]] std::optional<LayerId> free_transform_whole_layer() const;
  // The box was rotated or skewed since the session opened (or since the last reset).
  [[nodiscard]] bool free_transform_box_turned() const;
  // Distort or Perspective pulled the box into a quad no rotation and skew can make.
  [[nodiscard]] bool free_transform_box_distorted() const;
  // What the box does to its content: the layer, or its upright drawing after a reset.
  [[nodiscard]] QTransform free_transform_box_map() const;
  // A layer drawn upright from its text or contents, with the document map that leads there.
  struct UprightLayer {
    Layer layer;
    QTransform from_layer;
  };
  [[nodiscard]] bool free_transform_holds_upright_layer() const noexcept;
  // Stands the box upright about its center, at `scale_x` and `scale_y` (signed) times the size
  // of its content. `upright` replaces that content; null keeps it.
  bool stand_free_transform_box(double scale_x, double scale_y, std::shared_ptr<const UprightLayer> upright);
  // The same with the session's own rotation and skew alone; its flips and size stay.
  bool reset_free_transform_box_turn();
  // Warp Transform: a 4x4 Bezier control cage over the layer (Photoshop's warp
  // tool). Smart objects commit non-destructively (warp metadata + regenerated
  // SoLd); plain pixel layers bake destructively; text layers are refused.
  bool begin_warp_transform();
  void finish_warp_transform();
  void cancel_warp_transform();
  [[nodiscard]] bool warp_transform_active() const noexcept;
  // Single-session mode switch (Photoshop's options-bar warp toggle): leaves the
  // warp cage and enters free transform on the same pending session. The mesh
  // rides along uncommitted (the affine stage edits the baked hull box) and the
  // eventual commit composes both stages into ONE bake and ONE undo step; Esc
  // still cancels everything. The reverse switch is begin_warp_transform, which
  // carries a pending free-transform stage into the cage instead of discarding it.
  bool switch_warp_to_free_transform();
  // Skew, Distort and Perspective (GitHub issue 225; docs/free-transform.md). A Free
  // Transform session carries four corner offsets on top of its box, so the result
  // can be any quad. Edit > Transform picks a mode in which plain corner and edge
  // drags skew, distort or apply perspective; without one, Ctrl+drag a corner
  // distorts, Ctrl+drag an edge skews (Ctrl+Shift slides it along itself), and
  // Ctrl+Alt+Shift+drag a corner applies perspective.
  using TransformDistortMode = ::patchy::ui::TransformDistortMode;
  // Starts a Free Transform session if none is open, then sets the mode.
  bool begin_free_transform_mode(TransformDistortMode mode);
  [[nodiscard]] TransformDistortMode free_transform_distort_mode() const noexcept;
  // The session's corners in document space, in the order of the layer's own top
  // left, top right, bottom right and bottom left (a flip moves them on screen).
  [[nodiscard]] std::array<QPointF, 4> free_transform_quad() const;
  // Places the four corners (same order). Refused (false) for a non-affine quad on a
  // layer that cannot take one (see free_transform_accepts_non_affine).
  bool set_free_transform_quad(const std::array<QPointF, 4>& corners);
  // False when a target layer can only take an affine (parallelogram) result: type
  // layers, which must be rasterized first.
  [[nodiscard]] bool free_transform_accepts_non_affine() const;
  // Scripted Free Transform (layer.transform): one session on `layer_id` (a group
  // transforms its contents), corners placed where `place` maps the session box (the
  // layer's own TL, TR, BR, BL in document space), committed at once through the
  // interactive commit's per-type rules but without its own history entry (the script
  // run owns the undo snapshot) and without dialogs. Returns the refusal message, or an
  // empty string once committed.
  [[nodiscard]] QString apply_scripted_free_transform(
      LayerId layer_id, const std::function<std::array<QPointF, 4>(const std::array<QPointF, 4>& box)>& place,
      std::optional<TransformInterpolation> interpolation);
  // The Properties panel's layer size and position fields (GitHub issue 693). The frame is
  // the box Free Transform starts on for the layer selection (the active layer when no row
  // is selected): one layer's content, or the union of a folder's contents, a multi-layer
  // selection or a link group. One smart object reads as its placement instead (the placed
  // content's bounds, without its raster's soft edge). Always whole layers, a pixel
  // selection changes nothing.
  // `editable` is false when that session would refuse (a position lock, the Background,
  // a preview-only smart object) or one is open: the frame is then only a readout.
  // Empty when there is nothing to measure (no layer, no pixels, an adjustment layer) and
  // for a lone shape layer or an artboard, which have Properties rows of their own.
  struct LayerFrameState {
    QRectF rect;
    bool editable{false};
  };
  [[nodiscard]] std::optional<LayerFrameState> layer_frame_state() const;
  // Puts that frame at `rect` (document pixels). A new size runs one Free Transform
  // session scaled to it and committed at once with the interactive commit's rules
  // (pixels resample with the current interpolation, text and smart objects keep their
  // own transform, linked masks and linked layers follow), as one "Resize layer" history
  // entry. The same size at another place is a plain move by whole pixels, like an
  // arrow-key nudge ("Move layer"). False when nothing changed or the edit was refused
  // (refusals reach the status bar).
  bool set_layer_frame(const QRectF& rect);
  // Options-bar preset: bakes a style (warpArc/.../warpRise, bend percent, or Patchy's
  // own kCylinderWrapWarpStyle) into the working cage; manual handle drags flip the
  // reported style back to warpCustom.
  void apply_warp_style_preset(const QString& style, double value);
  // The options bar's Bend slider (GitHub issue 719 follow-up): between begin and end,
  // apply_warp_style_preset only moves the cage and marks the preview pending, so
  // paintEvent renders the latest bend once per frame at drag quality, like a handle
  // drag; end records the whole drag as one session step and renders the resting frame.
  void begin_warp_style_drag();
  void end_warp_style_drag();
  [[nodiscard]] bool warp_style_drag_active() const noexcept;
  [[nodiscard]] QString warp_style_preset() const;
  [[nodiscard]] double warp_style_preset_value() const noexcept;
  [[nodiscard]] int warp_handle_count() const noexcept;
  [[nodiscard]] QPointF warp_handle_document_position(int index) const;
  void set_warp_handle_document_position(int index, QPointF document_point);
  void set_transform_interpolation(TransformInterpolation interpolation) noexcept;
  [[nodiscard]] TransformInterpolation transform_interpolation() const noexcept;
  void set_transform_reference_point(CanvasAnchor anchor) noexcept;
  [[nodiscard]] CanvasAnchor transform_reference_point() const noexcept;
  // Which modifier state locks a corner-handle drag to the source aspect ratio.
  // Off (the default) matches current Photoshop: corners scale proportionally and
  // Shift releases the lock. On restores the older meaning, where a plain corner
  // drag distorts and Shift holds the ratio.
  void set_shift_keeps_transform_aspect(bool enabled) noexcept;
  [[nodiscard]] bool shift_keeps_transform_aspect() const noexcept;
  // True when a corner-handle drag under these modifiers must hold the source
  // aspect ratio. Shared by the pixel and path transform sessions so the two can
  // never disagree about what Shift means.
  [[nodiscard]] bool transform_drag_keeps_aspect(Qt::KeyboardModifiers modifiers) const noexcept;
  // Alt on a scale handle scales about the reference point instead of the
  // opposite edge (Photoshop). Shared predicate so every session agrees.
  [[nodiscard]] bool transform_drag_scales_about_reference(Qt::KeyboardModifiers modifiers) const noexcept;
  [[nodiscard]] std::optional<TransformControlsState> transform_controls_state() const;
  bool set_transform_controls_state(QPointF reference_position, double scale_x_percent,
                                    double scale_y_percent, double rotation_degrees);
  // Crop tool session (canvas_widget_crop.cpp). Picking the tool frames the
  // canvas (or the active selection) with handles; a drag inside that default
  // box lays out a new rect, handles adjust, the interior of a custom box moves
  // it, a drag off the box rotates it, Enter/Apply commits through the
  // crop-commit callback, Esc resets the box to the canvas. The rect lives in
  // document space and may extend past the canvas; the commit handler expands
  // the document. Switching tools cancels (never commits).
  [[nodiscard]] bool crop_session_active() const noexcept;
  [[nodiscard]] std::optional<QRect> crop_session_rect() const noexcept;
  // True once the box differs from the unrotated whole canvas: the Apply
  // button, the no-op commit guard, and the recovery busy check key on it.
  [[nodiscard]] bool crop_session_has_changes() const noexcept;
  // True when Esc or the X would change the box: it is not the automatic frame
  // (the canvas fitted to the ratio, GitHub issue 318).
  [[nodiscard]] bool crop_session_can_reset() const;
  // Box rotation in degrees about the rect center (0 until rotated).
  [[nodiscard]] double crop_session_angle() const noexcept;
  void commit_crop_session();
  void cancel_crop_session();
  // Puts the box back around the whole canvas (ratio-fitted), angle 0; Esc and
  // the options-bar X. Starts the session when the Crop tool has none.
  void reset_crop_session_to_canvas();
  // Resizes the pending box to `size` pixels about its center (the options-bar
  // Size fields); the box becomes custom. Ignored without a session.
  void set_crop_session_size(QSize size);
  // The Crop bar's Straighten button (GitHub issue 702, docs/crop-tool-straighten.md).
  // Armed, a press-drag draws a line instead of the usual gestures, and its release turns
  // the pending box about its center so the line is level or upright in the box's frame
  // (crop_straighten_degrees). One line per arming: the release disarms; a click without
  // a drag and Esc mid-line keep it armed. Ctrl held at a press draws one line without
  // arming. Every session reset or end disarms. Ignored without a session.
  void set_crop_straighten_armed(bool armed);
  [[nodiscard]] bool crop_straighten_armed() const noexcept;
  [[nodiscard]] bool crop_straighten_line_active() const noexcept;
  // Aspect constraint for new drag-outs and corner-handle drags. Both values
  // must be > 0 to constrain; a change re-fits the pending box inside itself
  // about its center (GitHub issue 66).
  void set_crop_ratio(double width, double height) noexcept;
  // The ratio's width and height trade places (the options bar's swap button, GitHub
  // issue 697): the automatic frame re-fits, a custom box under a set ratio trades its
  // width and height about its center instead of keeping its width.
  void swap_crop_ratio();
  [[nodiscard]] double crop_ratio_width() const noexcept;
  [[nodiscard]] double crop_ratio_height() const noexcept;
  // How the area outside the pending crop box draws (CropOverlayOptions,
  // canvas_types.hpp). Opacity clamps to 0..100; the color is stored opaque.
  void set_crop_overlay_options(const CropOverlayOptions& options);
  [[nodiscard]] const CropOverlayOptions& crop_overlay_options() const noexcept;
  // Size style's Width/Height link (GitHub issue 332): with no ratio set, every
  // handle drag keeps the box's drag-start width:height, through the same
  // constrained path a set ratio takes.
  void set_crop_keep_proportions(bool keep) noexcept;
  [[nodiscard]] bool crop_keep_proportions() const noexcept;
  // Composition guides drawn inside the crop box (GitHub issue 325). Orientation
  // flips the Triangle (0-1) and the Golden Spiral (0-3); the others ignore it.
  // only_while_dragging shows the guides only while the box is dragged, resized
  // or rotated (and while one is drawn out).
  enum class CropOverlay { None, Thirds, Grid, Diagonal, Triangle, GoldenRatio, GoldenSpiral };
  void set_crop_overlay(CropOverlay overlay, int orientation, bool only_while_dragging);
  [[nodiscard]] CropOverlay crop_overlay() const noexcept;
  [[nodiscard]] int crop_overlay_orientation() const noexcept;
  [[nodiscard]] bool crop_overlay_only_while_dragging() const noexcept;
  // Perspective Crop session (canvas_widget_perspective_crop.cpp, GitHub issue 328): a
  // drag lays out a box or four clicks place the corners; each corner then moves on
  // its own and the inside moves the quad. Enter/Apply hands the quad (document space,
  // output order TL, TR, BR, BL) to the commit callback; Esc/the X clear it; a tool
  // switch, edit lock or document swap cancel it. Session changes fire the crop
  // session callback.
  [[nodiscard]] bool perspective_crop_session_active() const noexcept;  // four corners placed
  [[nodiscard]] bool perspective_crop_session_pending() const noexcept;  // any corner or drag
  [[nodiscard]] std::optional<std::array<QPointF, 4>> perspective_crop_quad() const;
  // Places the four corners at once (scripts, tests); false for a folded quad or when
  // the Perspective Crop tool is not current. Corners are reordered upright.
  bool set_perspective_crop_quad(const std::array<QPointF, 4>& quad);
  void commit_perspective_crop_session();
  void cancel_perspective_crop_session();
  void set_perspective_crop_show_grid(bool show);
  // Makes the quad's left edge (in output terms) the result's top: the output turns a
  // quarter clockwise and the up marker moves with it. Ignored without a quad.
  void turn_perspective_crop_top();
  [[nodiscard]] bool perspective_crop_show_grid() const noexcept;
  // Ruler tool (canvas_widget_ruler.cpp, GitHub issue 331, docs/pick-tool.md): a
  // measuring line in document pixels, drawn only while the Ruler is the tool. It is a
  // view overlay: never saved, never an undo step, and a document swap clears it. A
  // drag draws one, its ends and body adjust it, Alt+drag from an end adds a second
  // leg (protractor). Changes fire the ruler changed callback.
  [[nodiscard]] std::optional<RulerLine> ruler_line() const;
  // Sets the line (tests, scripts); points round to whole pixels. A zero-length first
  // leg clears it.
  void set_ruler_line(const RulerLine& line);
  void clear_ruler_line();
  void set_ruler_changed_callback(std::function<void()> callback);
  // Straighten Layer: turns `layer_id` (a group turns its contents) by `ccw_degrees`
  // about its own center through the Free Transform commit, one undo step named
  // Straighten Layer. False, with the status-bar reason, when the layer cannot transform.
  bool straighten_layer(LayerId layer_id, double ccw_degrees);
  [[nodiscard]] std::optional<QRect> active_layer_document_rect() const noexcept;
  [[nodiscard]] RenderCacheDiagnostics render_cache_diagnostics() const noexcept;
  // Where the latest Clone or Healing press spent its time (patchy_perf_tests clonepress).
  [[nodiscard]] RetouchPressTimings last_retouch_press_timings() const noexcept { return last_retouch_press_timings_; }
  // True when the displayed frame reflects the current document: no recomposite
  // pending and no fire-and-forget async refresh in flight. Used by the
  // profiling stress test's settle loop.
  [[nodiscard]] bool render_settled() const noexcept;
  // The full composite the canvas shows, when it is current (null otherwise): dialogs that
  // need a picture of the whole document (Image Size's preview) reuse it instead of
  // compositing again.
  [[nodiscard]] QImage current_composite() const;
  // A deferred Move commit is still rendering its accurate patches.
  [[nodiscard]] bool move_commit_job_pending() const noexcept;
  void set_vector_preview_enabled(bool enabled);
  [[nodiscard]] bool vector_preview_enabled() const noexcept;
  [[nodiscard]] QString vector_preview_status() const;
  void set_vector_preview_status_callback(std::function<void(QString, bool)> callback);
  // set_document for undo/redo restores of the SAME logical document: identical
  // interaction-state reset, but when the restored document has the same
  // dimensions the previous frame stays in the render cache (as a stale frame
  // for should_defer_full_refresh_to_async) and the render diagnostics keep
  // counting, so history steps on big documents swap frames instead of
  // flashing checkerboard.
  void set_document_for_history_restore(Document* document, bool normal_composite_unchanged = false);
  // Draggable position markers for a preview dialog (the G'MIC Filter Library's point
  // parameters, docs/gmic.md): plain markers at document positions, nothing drawn around
  // them. `moved(index, document_position, finished)` runs while one is dragged and once
  // more, with finished true, on release. Handles win the press over the active tool.
  void set_preview_point_handles(std::vector<QPointF> document_positions,
                                 std::function<void(int, QPointF, bool)> moved);
  void clear_preview_point_handles();
  [[nodiscard]] int preview_point_handle_count() const noexcept;
  [[nodiscard]] QPointF preview_point_handle(int index) const;                  // document space
  [[nodiscard]] QPointF preview_point_handle_widget_position(int index) const;  // for tests and input

  // Where a paint stroke gets the mouse positions the platform folded into a
  // move event (coalesced_mouse_positions by default). Tests install a
  // provider to feed a burst of samples through one event.
  using CoalescedMousePositionsProvider = std::function<std::vector<QPointF>(const QMouseEvent&)>;
  void set_coalesced_mouse_positions_provider(CoalescedMousePositionsProvider provider);

  [[nodiscard]] bool processing_overlay_visible() const noexcept;
  [[nodiscard]] bool processing_operation_active() const noexcept;
  // delay_ms_override < 0 uses the standard delay (processing_overlay_delay_ms,
  // default 1000 ms); callers that already waited out their own threshold pass
  // 0 so the first tick shows the overlay (the script busy indicator).
  void begin_processing_operation(QString message = {}, int delay_ms_override = -1);
  void tick_processing_operation();
  // Replace the running operation's overlay text (a percentage, say); shown
  // by the next tick or repaint.
  void set_processing_operation_message(QString message);
  void end_processing_operation();
  // Non-blocking counterpart for background preview renders (filter and
  // adjustment dialogs): while at least one preview worker is in flight and
  // the standard overlay delay has passed, the processing overlay shows
  // "Rendering preview..." so a slow preview reads as working, not broken.
  // Callers pair begin at worker spawn with end in the queued completion.
  void begin_preview_render();
  void end_preview_render();
  // The percentage (0..100) the preview in flight has reached, shown after the badge's
  // text; negative (the default, restored when the last preview ends) shows none.
  void set_preview_render_progress(int percent);
  [[nodiscard]] int preview_render_progress() const noexcept { return preview_render_progress_; }
  // Dialog preview renders begun and not yet ended (begin/end_preview_render).
  [[nodiscard]] int preview_renders_in_flight() const noexcept { return preview_renders_in_flight_; }
  // True while the preview in flight replaces a draft already on screen: the badge reads
  // "Refining preview..." (reset when the last preview ends).
  void set_preview_render_refining(bool refining);
  // The badge's text for a preview render at its current progress.
  [[nodiscard]] QString preview_render_message() const;
  // True while a background full refresh (the deferred-async route that keeps
  // the previous frame on screen) or a deferred Move commit job has been
  // running longer than the standard overlay delay: the frame on screen is
  // then known to be out of date, and the overlay says "Processing..." so a
  // multi-second catch-up on a heavy document reads as working, not stuck.
  [[nodiscard]] bool background_refresh_overlay_visible() const noexcept;
  bool wait_for_processing_operation(std::function<bool()> operation_ready, bool allow_overlay = true);
  // True while a blocking processing wait is running. Input that arrives then is
  // wasm's re-entrant DOM delivery into the nested wait loop (docs/wasm.md); the
  // canvas drops presses and parks releases, and MainWindow's canvas event filter
  // must leave its click-swallow state untouched for such events.
  [[nodiscard]] bool processing_render_wait_active() const noexcept { return processing_render_wait_active_; }
  void force_refresh();
  void document_changed();
  void document_changed_async_preview();
  void layer_visibility_changed(LayerId id);
  void document_changed(QRect document_rect);
  void document_changed(QRegion document_region);
  void document_changed_effect_bounds(QRect document_rect);
  void document_changed_effect_bounds(QRegion document_region);
  // A live drag step's change (Path Select, Direct Select): always a region refresh, even
  // past half the canvas, so the fill moves in the same frame as the outline; past
  // kDragRegionRefreshMaxPixels on a large document an asynchronous recomposite that never
  // cancels the one in flight (GitHub #678).
  void document_changed_drag_region(QRegion document_region);
  // Invalidates the active grayscale target without invalidating the normal
  // compositor. Document channels are not part of the layer composite.
  void grayscale_target_changed(QRect document_rect,
                                DocumentChangeReason reason = DocumentChangeReason::Immediate);
  void select_all();
  void invert_selection();
  void clear_selection();
  // Drops every selected path anchor (the active path's and other layers'); true when
  // anything was selected. A shape tool's click off the canvas calls it.
  bool clear_path_anchor_selection();
  void reselect();
  [[nodiscard]] bool quick_mask_active() const noexcept;
  void set_quick_mask_active(bool active);
  void set_quick_mask_selected_areas(bool selected);
  // The Quick Mask overlay's color (opaque) and opacity in percent (Quick Mask Options).
  void set_quick_mask_overlay(QColor color, int opacity_percent);
  [[nodiscard]] QColor quick_mask_overlay_color() const noexcept;
  [[nodiscard]] int quick_mask_overlay_opacity() const noexcept;
  [[nodiscard]] const PixelBuffer& quick_mask_pixels() const noexcept;
  [[nodiscard]] std::uint64_t quick_mask_revision() const noexcept;
  [[nodiscard]] QRect fill_quick_mask(QColor color, QString history_label);
  // Smart Filter masks are edited in a canvas-owned gray8 buffer so a brush
  // gesture can update the overlay without regenerating the native filter
  // stack for every dab. `set` enters the target, `resync` replaces it after
  // undo/model changes without emitting a commit, and `clear` safely exits.
  [[nodiscard]] bool set_smart_filter_mask_edit_target(
      LayerId owner_id, PixelBuffer pixels, MaskDisplayMode mode = MaskDisplayMode::Overlay);
  [[nodiscard]] bool resync_smart_filter_mask_edit_target(LayerId owner_id, PixelBuffer pixels);
  void clear_smart_filter_mask_edit_target();
  [[nodiscard]] bool editing_smart_filter_mask() const noexcept;
  [[nodiscard]] std::optional<LayerId> smart_filter_mask_owner_id() const noexcept;
  [[nodiscard]] const PixelBuffer& smart_filter_mask_pixels() const noexcept;
  [[nodiscard]] std::uint64_t smart_filter_mask_revision() const noexcept;
  [[nodiscard]] QRect fill_smart_filter_mask(QColor color, QString history_label);
  [[nodiscard]] QRect invert_smart_filter_mask(QString history_label);
  // Image > Adjustments > Invert on the edit target when that is not the layer's pixels: the
  // layer mask, the Smart Filter mask or a saved channel, whole or, with a selection, the
  // selected part by the selection's strength. A target that is that very selection (Add
  // Layer Mask leaves it in place) is inverted whole. One edit; a target that takes none (a vector
  // mask, a color or spot channel, locked pixels) reports why and returns an empty rect.
  [[nodiscard]] QRect invert_edit_target(QString history_label);
  void finish_smart_filter_mask_edit();
  void cancel_smart_filter_mask_edit();
  // This canvas's marching ants: false hides them. View > Extras (Ctrl+H) sets it with
  // the Extras state while Extras covers selection edges, and any new selection resets it
  // to true, so a fresh selection always shows (docs/view-navigation.md, "Extras").
  void set_selection_edges_visible(bool visible) noexcept;
  [[nodiscard]] bool selection_edges_visible() const noexcept;
  // View > Show > Selection Edges: the app-wide per-item toggle, pushed in by MainWindow.
  void set_show_selection_edges(bool show) noexcept;
  [[nodiscard]] bool show_selection_edges() const noexcept;
  // View > Extras (Ctrl+H, GitHub issue 420), per canvas: off hides every overlay in
  // extras_covered() (the Show Extras Options choice, app-wide). A covered overlay draws
  // only while its own toggle is on and Extras is on (extra_shown).
  void set_extras_visible(bool visible);
  [[nodiscard]] bool extras_visible() const noexcept;
  // Ctrl+H: hides when any covered overlay shows (a selection drawn while Extras was off
  // counts), otherwise shows; posts a status message.
  void toggle_extras_visible();
  void set_extras_covered(std::uint32_t covered);
  [[nodiscard]] std::uint32_t extras_covered() const noexcept;
  [[nodiscard]] bool extra_shown(ViewExtra extra) const noexcept;
  // Whether the marching ants draw: the Show toggle and this canvas's flag.
  [[nodiscard]] bool selection_edges_drawn() const noexcept;
  void set_rulers_visible(bool visible);
  [[nodiscard]] bool rulers_visible() const noexcept;
  // Display unit for the ruler tick marks (the app-wide "view/rulerUnits" preference,
  // pushed in by MainWindow). Physical units derive tick geometry from the document's
  // per-axis print PPI.
  void set_ruler_unit(MeasurementUnit unit) noexcept;
  [[nodiscard]] MeasurementUnit ruler_unit() const noexcept;
  // Fired when the user picks a unit from the ruler's right-click menu; the host owns
  // the preference and pushes it back into every canvas.
  void set_ruler_unit_change_requested_callback(std::function<void(MeasurementUnit)> callback);
  void set_grid_visible(bool visible) noexcept;
  [[nodiscard]] bool grid_visible() const noexcept;
  void set_guides_visible(bool visible) noexcept;
  [[nodiscard]] bool guides_visible() const noexcept;
  // View > Show > Painted Pixel Outline (GitHub discussion 745,
  // docs/painted-pixel-outline.md): outlines everything on the active layer that is not
  // fully transparent. Screen only, off by default, an app-wide preference.
  void set_painted_pixel_outline_visible(bool visible);
  [[nodiscard]] bool painted_pixel_outline_visible() const noexcept;
  void set_painted_pixel_outline_style(const PaintedPixelOutlineStyle& style);
  [[nodiscard]] const PaintedPixelOutlineStyle& painted_pixel_outline_style() const noexcept;
  // Off while the Trace Image dialog is open (docs/legal-constraints-interface.md).
  void set_painted_pixel_outline_suspended(bool suspended);
  // Repaints when the outline is on; for changes that repaint nothing else, such as
  // another layer becoming active.
  void refresh_painted_pixel_outline();
  // View > Pixel Grid (GitHub issue 239): lines between pixels, each tinted from its own
  // pixel, from the pixel grid threshold up. On by default.
  void set_pixel_grid_visible(bool visible) noexcept;
  [[nodiscard]] bool pixel_grid_visible() const noexcept;
  // The pixel grid threshold in view-zoom percent (GitHub issue 600; Preferences > Units &
  // Grids, view/pixelGridMinZoom): one of kPixelGridMinZoomPercentChoices, default 600.
  void set_pixel_grid_min_zoom_percent(int percent) noexcept;
  [[nodiscard]] int pixel_grid_min_zoom_percent() const noexcept;
  // Whether the pixel grid draws at the current view zoom (toggle, Extras and threshold).
  [[nodiscard]] bool pixel_grid_drawn() const noexcept;
  // Whether the composite draws through the deep-zoom raster: from 600%, or from the pixel
  // grid threshold while the grid draws below that, so its lines sit on the raster's cells.
  [[nodiscard]] bool deep_zoom_pixels_active() const noexcept;
  void set_guides_locked(bool locked) noexcept;
  [[nodiscard]] bool guides_locked() const noexcept;
  void set_snap_enabled(bool enabled) noexcept;
  [[nodiscard]] bool snap_enabled() const noexcept;
  void set_snap_to_guides(bool enabled) noexcept;
  [[nodiscard]] bool snap_to_guides() const noexcept;
  void set_snap_to_grid(bool enabled) noexcept;
  [[nodiscard]] bool snap_to_grid() const noexcept;
  void set_snap_to_document(bool enabled) noexcept;
  [[nodiscard]] bool snap_to_document() const noexcept;
  void set_snap_to_layers(bool enabled) noexcept;
  [[nodiscard]] bool snap_to_layers() const noexcept;
  void set_snap_to_selection(bool enabled) noexcept;
  [[nodiscard]] bool snap_to_selection() const noexcept;
  void set_grid_subdivisions(int subdivisions) noexcept;
  [[nodiscard]] int grid_subdivisions() const noexcept;
  void set_grid_style(int style) noexcept;
  [[nodiscard]] int grid_style() const noexcept;
  void set_grid_color(QColor color) noexcept;
  [[nodiscard]] QColor grid_color() const noexcept;
  void set_guide_color(QColor color) noexcept;
  [[nodiscard]] QColor guide_color() const noexcept;
  // The pasteboard behind the document (GitHub issue 47). Unset, it is the theme's
  // `canvas_backdrop` role; a user color from the backdrop's right-click menu (a view
  // preference the host owns, `view/canvasBackdropColor`) replaces it in every window.
  void set_backdrop_color_override(std::optional<QColor> color);
  [[nodiscard]] std::optional<QColor> backdrop_color_override() const noexcept;
  [[nodiscard]] QColor backdrop_color() const;
  // Paints `area` with the pasteboard: the user color when one is set, otherwise the
  // theme's backdrop image over `canvas_backdrop` (theme_backdrop.hpp), otherwise
  // that color alone.
  void fill_pasteboard(QPainter& painter, const QRectF& area) const;
  // Fired by the backdrop menu's preset entries (nullopt = Default) and by its Select
  // Custom Color... entry; unset, the presets apply to this canvas alone.
  void set_backdrop_color_change_requested_callback(std::function<void(std::optional<QColor>)> callback);
  void set_custom_backdrop_color_requested_callback(std::function<void()> callback);
  void add_guide(GuideOrientation orientation, std::int32_t position_32);
  void clear_guides();
  void clear_selected_guides();
  [[nodiscard]] bool has_selected_guides() const noexcept;
  void expand_selection(int pixels);
  void contract_selection(int pixels);
  void border_selection(int pixels);
  void smooth_selection(int radius);
  void feather_selection(double radius);
  void select_layer_opaque_pixels(LayerId layer_id);
  void select_layer_mask_pixels(LayerId layer_id);
  void select_active_layer_opaque_pixels();
  [[nodiscard]] QRect fill_active_layer_mask(QColor color);
  [[nodiscard]] QRect clear_active_layer_mask();
  [[nodiscard]] PixelBuffer selection_as_grayscale() const;
  // The selection's coverage over `rect` (document space) as a gray8 plane, 0 outside it.
  [[nodiscard]] PixelBuffer selection_coverage_buffer(QRect rect) const;
  // Replaces the selection with a gray8 coverage plane over `bounds` (no history entry).
  void set_selection_from_coverage(QRect bounds, const PixelBuffer& coverage);
  void replace_selection_from_grayscale(const PixelBuffer& pixels, QString history_label);
  // Apply under a caller-owned history transaction (native script batches).
  void apply_grayscale_to_selection(const PixelBuffer& pixels);
  void grow_selection();
  void select_similar_to_selection();
  [[nodiscard]] std::optional<QRect> selected_document_rect() const noexcept;
  // The status-bar selection readout (GitHub issue 355): while a marquee or lasso drag is
  // in progress, the bounds of the shape being drawn; otherwise the selection's bounds
  // (live during a selection move). Reads only the region's stored extents and the
  // gesture's points, never the selection mask.
  [[nodiscard]] std::optional<QRect> selection_readout_rect() const;
  [[nodiscard]] const QRegion& selected_document_region() const noexcept;
  [[nodiscard]] std::uint8_t selection_alpha_at(QPoint point) const noexcept;
  [[nodiscard]] bool selection_has_partial_alpha() const noexcept;
  [[nodiscard]] bool has_selection() const noexcept;
  [[nodiscard]] bool selection_contains(QPoint point) const noexcept;
  [[nodiscard]] QPoint widget_position_for_document_point(QPoint document_position) const;
  // Fractional counterpart: tests use it to land presses on exact document
  // coordinates whatever the centred pan is.
  [[nodiscard]] QPointF widget_position_f(QPointF document_position) const;
  // The document pixel under a widget-local point, for drop handlers outside
  // the widget (document_position itself stays private).
  [[nodiscard]] QPoint document_point_for_widget_position(QPoint widget_position) const {
    return document_position(widget_position);
  }
  [[nodiscard]] QPointF document_point_for_widget_position(QPointF widget_position) const {
    return document_position_f(widget_position);
  }
  void set_before_edit_callback(std::function<void(QString)> callback);
  // The before-edit hook for an edit that belongs to a run (a held arrow-key layer nudge,
  // GitHub #659): the host pushes one entry for the first edit carrying `run_token` and
  // folds later ones with the same token into it while nothing else was recorded. Without
  // it, the plain before-edit callback fires for every edit of the run.
  void set_edit_run_before_edit_callback(std::function<void(QString, std::uint64_t run_token)> callback);
  // Paint-tool stroke lifecycle for the host's per-stroke history (docs/performance-strokes.md,
  // "History"): Begin fires right after the stroke's before-edit callback pushed its
  // snapshot and names the buffer the stroke will write (layer content, layer mask or
  // saved channel); Finish fires once the stroke is over with the union of every dirty
  // rectangle it reported, in document coordinates. Only the painting_ gestures (Brush,
  // Eraser, Clone, Healing, Smudge, the local adjustment brushes, Mixer Brush, Pattern
  // Stamp) emit it; Quick Mask and Smart Filter mask strokes never do.
  using PaintStrokeHistoryEvent = patchy::ui::PaintStrokeHistoryEvent;
  void set_paint_stroke_history_callback(std::function<void(const PaintStrokeHistoryEvent&)> callback);
  // Invoked when a selection-only edit completes and actually changed the
  // selection, so the host can push an undo entry holding the pre-edit state.
  // `coalesce` marks a continuation of a move sequence (drag/nudge): consecutive
  // coalescing edits collapse into the single entry holding the pre-sequence
  // state, so a run of moves is one undo step.
  void set_selection_history_callback(std::function<void(QString, SelectionSnapshot, bool coalesce)> callback);
  void set_quick_mask_changed_callback(std::function<void()> callback);
  // Receives one completed gesture/command. PixelBuffer copies are COW, so the
  // host may retain the result while rebuilding FEid and the filtered preview.
  void set_smart_filter_mask_committed_callback(
      std::function<bool(LayerId, QString, PixelBuffer, QRegion)> callback);
  // Invoked when the effective combine mode changes (tool switch, mode button,
  // or live Shift/Alt) so the Options-bar mode buttons can follow.
  void set_selection_mode_changed_callback(std::function<void(SelectionMode)> callback);
  void set_color_picked_callback(std::function<void(QColor)> callback);
  // A held pick (the Pick tool or a paint tool's Alt eyedropper) is in progress, and the
  // callback that runs when it ends: MainWindow saves the colors once then, not per move
  // (GitHub #478).
  [[nodiscard]] bool color_pick_active() const noexcept { return color_picking_; }
  void set_color_pick_finished_callback(std::function<void()> callback) {
    color_pick_finished_callback_ = std::move(callback);
  }
  // Reports a pick the Eyedropper tool made with Alt held, which lands in the
  // background color (GitHub issue 150); the canvas has already stored it.
  void set_background_color_picked_callback(std::function<void(QColor)> callback) {
    background_color_picked_callback_ = std::move(callback);
  }
  // Runs after either color callback, and alone when a held pick moves to a pixel of the same
  // color with another alpha (GitHub issue 891).
  void set_sample_picked_callback(std::function<void(const PickedSample&)> callback) {
    sample_picked_callback_ = std::move(callback);
  }
  void set_transient_read_interaction(std::function<void(const CanvasReadGesture&)> callback,
                                      QCursor cursor = Qt::CrossCursor);
  void clear_transient_read_interaction();
  [[nodiscard]] bool has_transient_read_interaction() const noexcept;
  void set_curves_clipping_preview(std::optional<CurvesClippingMode> mode,
                                   std::optional<CurvesChannel> channel = std::nullopt);
  [[nodiscard]] std::optional<CurvesClippingMode> curves_clipping_preview_mode() const noexcept;
  // Soft proof and gamut warning (docs/cmyk.md): a view of the canvas only. Null turns
  // it off. Document pixels, the render cache, color readouts and exports never see it.
  void set_proof_display_transform(std::shared_ptr<const CmykProofTransform> transform);
  [[nodiscard]] const std::shared_ptr<const CmykProofTransform>& proof_display_transform() const noexcept {
    return proof_display_transform_;
  }
  // What the canvas draws for `image` under the proof (the image itself when it is off).
  // The reference is valid until the next call.
  [[nodiscard]] const QImage& proof_display_image(const QImage& image);
  // Invoked when the canvas itself changes brush/gradient parameters (size
  // drag gesture, opacity/flow digit keys) so the options bar can resync.
  void set_brush_settings_changed_callback(std::function<void()> callback);
  void set_pen_button_action_callback(std::function<void(PenButtonAction)> callback);
  void set_text_requested_callback(std::function<void(QPoint, QRect)> callback);
  // The exact document point (between whole pixels) of the press the text-requested callback is
  // being called for; nullopt outside such a call and for requests that are not a press on
  // existing text. MainWindow::add_text_at places the caret of the text it opens from it.
  [[nodiscard]] std::optional<QPointF> text_request_precise_point() const noexcept {
    return text_request_precise_point_;
  }
  // Type Mask (GitHub issue 670; docs/type-mask.md). The modifiers of the press that opened the
  // last Type Mask session: Shift adds its letters to the selection, Alt subtracts, both
  // intersect, none replaces.
  [[nodiscard]] Qt::KeyboardModifiers type_mask_press_modifiers() const noexcept {
    return type_mask_press_modifiers_;
  }
  // While a Type Mask session is open the canvas is tinted, the letters (the session's preview
  // layer `preview_layer`, when it has one yet) left clear. nullopt `session` ends the tint.
  struct TypeMaskOverlay {
    std::optional<LayerId> preview_layer;
  };
  void set_type_mask_overlay(std::optional<TypeMaskOverlay> session);
  // Shows `preview`, a copy of the document with something in it not decided yet (a font the
  // pointer is over in the Type tool's list, GitHub issue 887), without touching the document:
  // where the two differ, the copy is composited in the background and drawn over the frame.
  // The document, its render cache and everything that reads them stay as they are, so
  // clear_document_preview() shows the document again at once. The newest call wins; one still
  // rendering is dropped. A change of the document ends the preview, unless
  // hold_document_preview() keeps it over the change that makes it real;
  // release_document_preview() then ends it once the frame shows the changed document.
  // docs/font-canvas-preview.md.
  void show_document_preview(std::shared_ptr<const Document> preview);
  void clear_document_preview();
  void hold_document_preview() noexcept;
  void release_document_preview();
  // On screen now, and still being composited.
  [[nodiscard]] bool document_preview_shown() const noexcept { return document_preview_.has_value(); }
  [[nodiscard]] bool document_preview_pending() const noexcept { return document_preview_requested_ != nullptr; }
  // The document on screen: the preview's while one is shown. The letters of an open Type Mask
  // session and the pasteboard are drawn from it.
  [[nodiscard]] const Document& previewed_document() const;
  [[nodiscard]] bool type_mask_overlay_active() const noexcept { return type_mask_overlay_.has_value(); }
  // The Type-tool press that opens a session on an existing layer keeps the rest of its gesture
  // on the canvas (Qt delivers a gesture to the widget that took the press), so the canvas hands
  // the drag to the host: begin = true right after the session opened (returns whether a live
  // editor is there to select in), then begin = false with each left-held move's widget point.
  void set_text_entry_selection_drag_callback(std::function<bool(QPointF, bool)> callback);
  // Edge scrolling during drags (GitHub issue 809; docs/view-navigation.md, "Edge scrolling
  // during drags"). The canvas's own drags join by themselves (edge_scroll_drag_active). A drag
  // another object runs over the canvas (the Type tool's selection drags inside an open line,
  // which MainWindow's event filter handles) calls track_external_drag_edge_scroll with the
  // pointer of each move it applied and how far out it scrolls (`reach`: a text selection
  // drag scrolls wherever the pointer is outside the view); `reapply` applies the drag again at
  // a global position after each scroll step and returns false once the drag is over. The
  // release, or whatever else ends the drag, calls end_external_drag_edge_scroll.
  void track_external_drag_edge_scroll(QPointF global_position, DragEdgeScrollReach reach,
                                       std::function<bool(QPointF global_position)> reapply);
  void end_external_drag_edge_scroll();
  [[nodiscard]] DragEdgeScroller::State drag_edge_scroll_state() const noexcept;
  // The viewport and the strips beside it that scroll, in widget coordinates, with the reach
  // of the drag that is tracked now.
  [[nodiscard]] DragEdgeScrollArea drag_edge_scroll_area() const;
  // Tests: with the timer off the view scrolls only through step_drag_edge_scroll_for_testing,
  // which does what one timer shot would and reports whether the view scrolled.
  void set_drag_edge_scroll_timer_enabled_for_testing(bool enabled);
  bool step_drag_edge_scroll_for_testing();
  // Type tool + Ctrl (GitHub issue 216): a press on a text layer drags it like the Move tool and
  // the Type tool stays active. text_layer_move_target_at says whether a Ctrl press at
  // widget_point has a text layer to move.
  [[nodiscard]] bool text_layer_move_target_at(QPoint widget_point) const;
  // Starts that drag of `id` from a press at widget_point (false, with the status message, when
  // the layer cannot move). `finished` runs once when the gesture ends (released, a click that
  // never dragged, or canceled). A host whose widget took the press (the inline editor, which
  // its commit removes) passes one to resume typing; the canvas then grabs the mouse so the rest
  // of the gesture reaches it.
  bool begin_text_layer_move(LayerId id, QPoint widget_point, std::function<void()> finished = {});
  void set_active_layer_changed_callback(std::function<void(LayerId)> callback);
  // Digit keys with a tool that has no opacity of its own (Move, the selection and path
  // tools; GitHub issue 527) ask the host to set the selected layers' opacity to `percent`.
  void set_layer_opacity_digit_callback(std::function<void(int)> callback);
  // A bare digit set the Brush's Flow because Airbrush is on (the Photoshop swap): the host
  // flashes the options bar's Flow field and Airbrush box so the change does not look like
  // a bug (local-035).
  void set_airbrush_flow_digit_callback(std::function<void()> callback);
  // The 0-9 opacity keys (and Shift+digits for Flow). keyPressEvent calls it, and so does the
  // main window for a digit typed while a panel or the tool palette has focus (GitHub issue
  // 562). False when the key is not one the current tool takes.
  bool handle_opacity_digit_key(int key, Qt::KeyboardModifiers modifiers, bool auto_repeat);
  // Tool Opacity -1/+1/-10/+10 (GitHub issue 645): moves the current tool's own opacity (the
  // Gradient's, Smudge's Strength, else the brush Opacity) by delta. False for a tool without one.
  bool step_tool_opacity(int delta);
  // The canvas asks the host (the layer panel is the selection's source of
  // truth) to make exactly these layers selected with active_id current; the
  // host pushes the result back through set_selected_layer_ids. Move-tool
  // modifier clicks and rectangle selection use this; unset, the canvas applies the selection to
  // itself directly. Empty layer_ids means "deselect every layer" (the host
  // also clears the document's active layer); active_id is unused then.
  void set_layer_selection_requested_callback(std::function<void(std::vector<LayerId>, LayerId)> callback);
  // Alt-drag with the Move tool (GitHub issue 69): asked once, when the press
  // turns into a drag, to duplicate these selection roots. The host duplicates
  // them, selects the copies (set_selected_layer_ids) and returns true; the
  // canvas then drags movable_layer_ids(), the copies. False keeps the
  // originals moving. Unset, Alt-drag is a plain move. The host records the duplicate as
  // an edit run with `edit_run_token` (push_undo_snapshot): the release's move joins that
  // undo step, so the copy drag is one step (GitHub issue 865 follow-up).
  void set_move_duplicate_requested_callback(std::function<bool(std::vector<LayerId>, std::uint64_t)> callback);
  // Commit of a pending crop rect + box angle (document geometry lives on
  // MainWindow).
  void set_crop_commit_requested_callback(std::function<void(QRect, double)> callback);
  // Fired when a crop session is established, cancelled, or committed so the
  // options bar and info panel can resync.
  void set_crop_session_changed_callback(std::function<void()> callback);
  // Commit of a pending Perspective Crop quad (document space, TL, TR, BR, BL).
  void set_perspective_crop_commit_requested_callback(std::function<void(std::array<QPointF, 4>)> callback);
  // Every artboard edit the canvas gestures ask for (canvas_widget_artboard.cpp,
  // docs/artboards.md): the Artboard tool's create/move/resize/add, a label click or
  // double-click. MainWindow applies them with an undo step.
  void set_artboard_edit_requested_callback(std::function<void(const ArtboardEditRequest&)> callback);
  // Artboard tool options the canvas reads: the size a click (no drag) or an add button
  // makes when there is nothing to copy the size from.
  void set_artboard_default_size(QSize size) noexcept;
  [[nodiscard]] bool artboard_drag_active() const noexcept;
  // A field scrub's live preview (the Properties and options-bar artboard X/Y/W/H): the
  // canvas shows artboard `id` at `rect` as an Artboard-tool drag does (a same-size rect
  // moves the artboard's pixels along, any other draws the resize outline), with any tool
  // and without touching the document. The caller commits once when the scrub ends, then
  // calls end_artboard_rect_preview (which leaves a mouse drag alone).
  void preview_artboard_rect(LayerId id, QRect rect);
  void end_artboard_rect_preview();
  // Keeps the artwork still on screen after an edit moved every document coordinate by
  // `document_shift` (an artboard edit that grew the canvas up or left).
  void shift_view_for_document_offset(QPoint document_shift);
  // Fired after a Move-tool drag re-nested layers into or out of artboards (the canvas
  // applies auto-nesting inside the move's undo step; MainWindow refreshes its panels).
  void set_layers_moved_callback(std::function<void(const std::vector<LayerId>&)> callback);
  // Artboard auto-nesting for Move-tool drags (the Auto-Nest Layers option): the drag
  // previews, and the release applies, the artboard each moved layer lands in.
  void set_artboard_auto_nest(bool enabled) noexcept;
  // The selected artboard when the Layers panel selection is exactly one artboard (the
  // Move tool then moves the artboard itself, rect and content together).
  [[nodiscard]] std::optional<LayerId> selected_root_artboard_id() const;
  // The topmost artboard whose name label is under a widget point, for every tool.
  [[nodiscard]] std::optional<LayerId> artboard_label_at(QPoint widget_point) const;
  void set_status_callback(std::function<void(QString)> callback);
  // The commands the host offers in the canvas context menu when a right-click
  // lands on the selection (Remove Object, Fill, Stroke, ...); a nullptr entry
  // is a separator. The actions stay owned by the host.
  void set_selection_context_actions_callback(std::function<QList<QAction*>()> callback);
  // Offered while a selection tool is active and the click is not inside a selection
  // (Select Subject, Select Background, Remove Background).
  void set_selection_tool_context_actions_callback(std::function<QList<QAction*>()> callback);
  // Offered first, anywhere on the canvas, while the Zoom tool is active (Zoom In, Zoom
  // Out, Fit on Screen, ...); same contract.
  void set_zoom_tool_context_actions_callback(std::function<QList<QAction*>()> callback);
  // Offered alone while a Free Transform, Warp or path transform session is open (Apply,
  // Cancel, the transform types, the session turns and flips); the right-click itself
  // never applies or cancels the session. Same contract.
  void set_transform_session_context_actions_callback(std::function<QList<QAction*>()> callback);
  // Offered first while the Crop tool has its session (Apply, Cancel, the ratio presets).
  void set_crop_context_actions_callback(std::function<QList<QAction*>()> callback);
  // Offered last, anywhere on the canvas and the pasteboard, while the window is in a
  // full-screen screen mode (Exit Full Screen, GitHub issue 212); same contract.
  void set_screen_mode_context_actions_callback(std::function<QList<QAction*>()> callback);
  // Asked first, while a footprint painting tool is active (tool_uses_brush_footprint_cursor)
  // and no transform session is open, to put the brush settings rows (Size, Soft, Roundness,
  // Angle, Smooth) at the top of the panel the right-click opens for it (GitHub issue 734).
  // The host's rows are children of `panel`, so they die with it; for a tool without such
  // settings it adds nothing and the canvas shows its usual menu.
  void set_brush_context_rows_callback(std::function<void(CanvasBrushPanel& panel, CanvasTool tool)> callback);
  // The open brush settings panel, or nullptr. It stays open while the user paints (desk card
  // local-100); a right press on the canvas, Escape, one of its commands, another tool,
  // document or window, and a transform session close it.
  [[nodiscard]] CanvasBrushPanel* brush_panel() const;
  // Returns whether one was open.
  bool close_brush_panel();
  // Asked when a plain Escape reaches the end of keyPressEvent with nothing of the
  // canvas's own to cancel, before Escape's layer deselection; true consumes it (the
  // host leaves a full-screen screen mode, GitHub issue 212).
  void set_unused_escape_callback(std::function<bool()> callback);
  // Left and Right turn a brush tip that has a direction (brush_tip_has_direction, GitHub
  // issue 708): the canvas asks the host, which owns the tip's angle, to turn it by this many
  // degrees (negative is counterclockwise on screen). False leaves the key to the layer nudge.
  void set_brush_rotate_callback(std::function<bool(int degrees)> callback);
  // The commands the host offers when a right-click lands on the active vector
  // shape layer (Shape Appearance, Free Transform, ...); same contract.
  void set_shape_context_actions_callback(std::function<QList<QAction*>()> callback);
  // The commands the host offers when a Move-tool right-click lands inside the
  // Move outline of the active layer that is not a shape or a group (Free
  // Transform); same contract.
  void set_layer_context_actions_callback(std::function<QList<QAction*>()> callback);
  // The layer commands that close the layer part of the menu (Duplicate Layer, Convert to
  // Smart Object or the Smart Objects submenu): with a selection tool anywhere on the
  // document, and with the Move tool inside the active layer's Move outline. Same contract.
  void set_layer_commands_context_actions_callback(std::function<QList<QAction*>()> callback);
  // One row of the host's part of the path tools' right-click menu: an action, a
  // separator (everything empty), or a submenu (a title, with `submenu_actions` as its
  // rows; nullptr in there is a separator).
  struct PathContextEntry {
    QAction* action{nullptr};
    QString submenu_title;
    QString submenu_object_name;
    QList<QAction*> submenu_actions;
  };
  // The path commands the host appends to the path tools' right-click menu
  // (Fill Path, Stroke Path, Make Selection, ...; GitHub issue 396). Called
  // while the menu is built, so the host may target the menu's path in the
  // Paths panel first. The actions are the host's own, so enable state and
  // hotkeys stay in step.
  void set_path_context_actions_callback(std::function<QList<PathContextEntry>()> callback);
  // Blocking refusals (the tool action did NOT happen) report through this
  // callback so the host can present them as errors; unset, they fall back to
  // the plain status callback.
  void set_error_status_callback(std::function<void(QString)> callback);
  void set_info_callback(std::function<void(CanvasInfoState)> callback);
  // Re-emit the info state (cursor position, color, selection rect) from the current cursor
  // position, for refreshes that are not driven by a canvas mouse event (selection edits via
  // keyboard or menus, document tab switches).
  void refresh_info_display() const;
  void set_document_changed_callback(std::function<void()> callback);
  void set_document_changed_callback(std::function<void(DocumentChangeReason)> callback);
  void set_view_changed_callback(std::function<void()> callback);
  void set_transform_controls_changed_callback(std::function<void()> callback);
  // Re-render a just-transformed text layer's glyphs crisply through its stored transform.  Returns
  // true if it replaced the layer's pixels/bounds (so the resampled bitmap is overridden).
  void set_text_layer_transform_render_callback(std::function<bool(LayerId)> callback);
  // Asked before a Free Transform that changes geometry commits, with every layer it would
  // transform. False cancels the whole transform (GitHub issue 185: the missing-font warning).
  void set_missing_font_transform_confirm_callback(std::function<bool(const std::vector<LayerId>&)> callback);
  void set_smart_object_transform_render_callback(std::function<bool(LayerId)> callback);
  // Draws a text layer or Smart Object of the document upright, linked masks included, where
  // `placed` (committed layer -> document) puts it; the identity keeps its center and size.
  // Reports why and returns false when it cannot.
  void set_upright_layer_render_callback(std::function<bool(LayerId, const QTransform& placed)> callback);
  // The natural-size decode of a smart object's source for the Warp cage: embedded
  // bytes, or a linked file resolved against the owning document's folder (the canvas
  // has no path). On failure `error` receives the reason to show (a missing linked
  // file names the file); an unset callback falls back to embedded bytes only.
  void set_smart_object_source_image_callback(
      std::function<std::optional<QImage>(LayerId, QString* error)> callback);
  // A paint tool pressed on a smart-object layer: the host offers to rasterize the
  // layer or open its contents. The triggering press is consumed either way (the
  // modal prompt swallows the release, so the stroke never starts).
  void set_smart_object_paint_prompt_callback(std::function<void(LayerId)> callback);
  void set_selected_layer_ids(std::vector<LayerId> layer_ids);

protected:
  // ShortcutOverride (canvas-owned Backspace/Delete during magnetic traces and guide
  // editing) + macOS trackpad pinch zoom (QNativeGestureEvent).
  bool event(QEvent* event) override;
  void paintEvent(QPaintEvent* event) override;
  void wheelEvent(QWheelEvent* event) override;
  void resizeEvent(QResizeEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;
  void mouseMoveEvent(QMouseEvent* event) override;
  void mouseReleaseEvent(QMouseEvent* event) override;
  // Pointer moves over the canvas (docs/interactive-previews-drag-coalescing.md, "Rule for new
  // drags"): the first move of an event-loop pass is applied at once; later ones in the same
  // pass only record their position, and one queued apply at the end of the pass takes the
  // latest. Wayland and pens deliver every motion, so a queue of them would otherwise be worked
  // through one by one. EVERY move does this, whatever the tool: hovers and drags, a mouse's and
  // a pen's (dispatch_tablet_as_mouse makes a pen's mouse moves under handling_tablet_event_;
  // each recorded one keeps its own pen sample). There is no list to join (discussion #883).
  // Returns true when `event` was recorded instead of handled.
  bool defer_coalesced_drag_move(const QMouseEvent& event);
  void begin_drag_move_pass();
  void end_drag_move_pass();
  // Applies a recorded move now (presses, releases, keys, the wheel, focus loss and the pointer
  // leaving call it first).
  void flush_pending_drag_move();
  // The drags that build a path from their points: they must lose none, so every recorded
  // position reaches the replayed move (pending_stroke_positions_). Such a drag joins this list
  // and its mouseMoveEvent branch walks replayed_drag_positions (a paint stroke:
  // coalesced_stroke_positions, which adds the samples the platform folded into the event).
  // Every other drag is positional: its newest point is all it needs.
  // ui_every_canvas_tool_coalesces_queued_moves holds each tool to it.
  [[nodiscard]] bool drag_keeps_every_point() const noexcept {
    return coalescing_retouch_stroke() || lassoing_ || (polygon_lassoing_ && polygon_lasso_button_down_) ||
           quick_selecting_ || spot_healing_stroke_active_;
  }
  // The canvas drags that scroll the view from its edges (GitHub issue 809): a Move drag (the
  // Type tool's and the painting tools' Ctrl drags included), a Free Transform move (a pasted
  // or floating selection too) and the text selection drag that follows the press that opened
  // a line. Each maps its pointer through the view, so a replayed move after a scroll step
  // carries it along.
  [[nodiscard]] bool edge_scroll_drag_active() const noexcept;
  // How far out the tracked drag scrolls: anywhere outside the view for a text selection drag,
  // the rulers and scroll bars only for the others.
  [[nodiscard]] DragEdgeScrollReach drag_edge_scroll_reach() const noexcept;
  // Scrolls by `step` widget pixels; false when the view did not move.
  bool scroll_view_for_drag(QPointF step);
  // After a handled move, a release or a cancel: tracks the canvas drag that is running, or
  // ends the tracking of one that stopped. `applied_move` is the move just handled.
  void sync_canvas_drag_edge_scroll(const QMouseEvent* applied_move);
  void replay_drag_move_after_edge_scroll();
  void end_drag_edge_scroll();
  [[nodiscard]] bool path_edit_drag_moves_points() const noexcept {
    return path_drag_mode_ == PathEditDrag::Anchors || path_drag_mode_ == PathEditDrag::HandleIn ||
           path_drag_mode_ == PathEditDrag::HandleOut;
  }
  // Every paint stroke, each taking every recorded position as a folded sample: Clone and
  // Healing (GitHub #597), Smudge and the toning brushes (Dodge, Burn, Sponge, Blur, Sharpen;
  // GitHub #660), Brush and Eraser, whose queued moves then paint their spaced dabs in one batch
  // (GitHub #677 follow-up), and Mixer Brush and Pattern Stamp (the November 2026 drag audit).
  // A Selection Brush stroke takes them the same way (GitHub issue 801).
  [[nodiscard]] bool coalescing_retouch_stroke() const noexcept { return painting_ || selection_brushing_; }
  [[nodiscard]] bool toning_stroke_tool_active() const noexcept {
    return tool_ == CanvasTool::Smudge || tool_ == CanvasTool::Dodge || tool_ == CanvasTool::Burn ||
           tool_ == CanvasTool::Sponge || tool_ == CanvasTool::BlurBrush || tool_ == CanvasTool::SharpenBrush ||
           tool_ == CanvasTool::ColorReplace || tool_ == CanvasTool::BackgroundEraser;
  }
  void cancel_pointer_gestures();
  // Esc during the drag that draws a gradient, a line or a shape: drops it. Nothing was written and
  // no undo step recorded before the release, so there is nothing to put back.
  void cancel_shape_drag();
  void mouseDoubleClickEvent(QMouseEvent* event) override;
  void tabletEvent(QTabletEvent* event) override;
  void enterEvent(QEnterEvent* event) override;
  void focusInEvent(QFocusEvent* event) override;
  void leaveEvent(QEvent* event) override;
  void hideEvent(QHideEvent* event) override;
  void keyPressEvent(QKeyEvent* event) override;
  void keyReleaseEvent(QKeyEvent* event) override;
  void focusOutEvent(QFocusEvent* event) override;
  void timerEvent(QTimerEvent* event) override;
  bool eventFilter(QObject* watched, QEvent* event) override;

private:
  enum class TransformHandle {
    None,
    Move,
    TopLeft,
    Top,
    TopRight,
    Right,
    BottomRight,
    Bottom,
    BottomLeft,
    Left,
    Rotate
  };

  // Which areas of a transform box transform_handle_at reports (GitHub issue 176).
  // HandlesOnly: the eight handle squares, the Rotate stem handle, and the inside
  // (Move). EdgesAndCorners adds a band along each edge (that side's resize handle),
  // a band just outside each corner (Rotate), and a Move core that a small box keeps
  // ahead of its handles. ResizeHandles is the eight handle squares alone, the nearest
  // one where they overlap: no Rotate, no Move. ResizeHandlesAndRotate (the shape tools'
  // box, GitHub issues 690 and 716) adds the EdgesAndCorners rotate band just outside each
  // corner, and reports the inside as Move; its edges stay plain (no resize band).
  enum class TransformHitZones { HandlesOnly, EdgesAndCorners, ResizeHandles, ResizeHandlesAndRotate };
  // What a Free Transform handle drag does (transform_drag_kind_for, chosen at press;
  // retarget_transform_drag switches it when the modifiers change mid-drag).
  enum class TransformDragKind { Scale, DistortCorner, SkewCorner, PerspectiveCorner, MoveEdge, SlideEdge };

  enum class StrokeConstraintAxis {
    None,
    Horizontal,
    Vertical
  };

  struct BrushStrokeLayerSnapshot {
    LayerId layer_id{0};
    Rect bounds{};
    PixelBuffer pixels{};
    bool background_extension{false};
  };

  struct EffectiveBrushInput {
    int size{12};
    OpacityValue opacity;
    int softness{75};
    int roundness{100};
    double angle_degrees{0.0};
  };

  struct BrushCursorCache {
    CanvasTool tool{CanvasTool::Brush};
    int brush_size{0};
    int brush_softness{0};
    int diameter{0};
    int extent{0};
    bool one_pixel{false};
    double view_rotation{0.0};
    int view_flips{0};
    QCursor cursor{};
  };

  struct MovingLayer {
    LayerId id{};
    Rect original_bounds{};
    std::optional<Rect> original_opaque_bounds{};
    // True when the layer's own style renders OR any ancestor group's style
    // does: a styled ancestor re-renders its silhouette and exterior effects
    // for every preview patch, so its children share the expensive path.
    bool expensive_style{false};
    // Summed padding of every styled ancestor group (the compositor outsets
    // per nesting level); the leaf's own style padding lives in
    // layer_bounds_with_effects, not here.
    int ancestor_effect_padding{0};
  };

  // A mask a Move carries (docs/move-tool.md, "Masks that move"): the linked masks of a
  // moved folder, of the folders inside it, and of the layers inside it that have no
  // pixels of their own to move (adjustment layers). The Move itself is moving_layers_.
  struct MovingMask {
    LayerId id{};
    // A layer of moving_layers_, listed only so previews place its vector mask: the
    // bounds overrides carry pixels and raster masks, and the commit moves the layer.
    bool pixels_move{false};
    // Visible content under the mask that stays put (locked layers, adjustments), as a
    // document rect with effect padding, and where the mask differs from its outside
    // value at rest. Both empty when everything under the mask moves with it.
    Rect still_content{};
    Rect reach{};
  };

  // One transformable leaf of a multi-target Free Transform session (a selected
  // folder flattens to its leaves, like the Move tool's movable_layer_ids).
  // expensive_style / ancestor_effect_padding mirror MovingLayer's fields.
  struct TransformTarget {
    LayerId id{};
    Rect original_bounds{};
    QRect source_local_rect{};
    QImage source_image{};
    bool expensive_style{false};
    int ancestor_effect_padding{0};
  };
  struct TransformTargetCollection {
    std::vector<TransformTarget> targets;
    // Layers whose linked masks ride along without pixel content: groups with
    // masks, adjustment leaves, empty-pixel leaves with linked masks.
    std::vector<LayerId> mask_only_ids;
    // Normalized panel roots (root_drop_layer_ids), sorted; the teardown
    // comparisons keep the session alive for an identical re-selection.
    std::vector<LayerId> root_ids;
    QString refusal;  // non-empty => refuse the session (already translated)
    // Refusal that must surface through show_layer_position_locked_message()
    // instead of a plain status string, matching the single-layer guard.
    bool position_lock_refusal{false};
    bool use_single_layer_path{false};
  };

  [[nodiscard]] QImage render_document_image() const;
  void ensure_render_cache();
  // The merged document; `hidden_layer_ids` leaves those layers out (the retouch
  // tools' Current & Below sample).
  [[nodiscard]] QImage render_document_image_with_processing(const std::vector<LayerId>& hidden_layer_ids = {});
  // Stroke-start source snapshot for the retouch tools (Clone, Healing, Spot
  // Healing, Patch), by the Sample choice: the merged document, the composite of the
  // active layer and everything below it, or the active pixel layer alone (null
  // QImage when the choice needs an active layer and there is none). Captured once
  // per gesture, never per move.
  [[nodiscard]] QImage retouch_source_snapshot();
  void set_document_internal(Document* document, bool preserve_frame_for_same_size,
                             bool normal_composite_unchanged = false);
  void start_async_render_cache_refresh();
  // Light layers (render/light_render.hpp) read the picture below them, so a change there can
  // alter every pixel above. While a stroke or a drag runs the frame on screen keeps its
  // pictures: patches are rendered with the same ones and always fit it. settle_frame_light
  // renders the frame anew once the change is over, in the background on a large canvas.
  // Without a Light layer all of this costs one walk over the layer list per change.
  [[nodiscard]] Document with_frame_light(const Document& document) const;
  // `document` itself when the frame has no pictures, else such a copy.
  [[nodiscard]] std::shared_ptr<const Document> frame_light_document(const Document& document) const;
  void adopt_frame_light(std::uint64_t state, std::shared_ptr<const LightPictureSet> pictures);
  void adopt_frame_light_of_document();
  void settle_frame_light();
  void queue_frame_light_settle(int delay_ms);
  // build_preview_scaled_document with the full-size pictures held on the copy.
  [[nodiscard]] static Document light_scaled_document(const Document& document, int level, PreviewScaleCache* cache);
  // The region a preview refresh must re-render over the frame on screen, or
  // nullopt for a full render (GitHub #601 follow-up).
  [[nodiscard]] std::optional<QRegion> async_preview_region(const Document& snapshot) const;
  void install_async_frame(QImage image, std::vector<QImage> mips, const std::shared_ptr<const Document>& snapshot);
  // Takes a background refresh's clipping view (Curves/Levels, #687) after its frame was
  // installed, or rebuilds it when the view changed while the refresh ran.
  void install_async_clipping_preview(QImage clipping, std::vector<QImage> mips,
                                      std::optional<CurvesClippingMode> mode, std::optional<CurvesChannel> channel);
  void document_changed_async_preview_impl(bool preserve_scaled_document);
  void cancel_async_render_cache_refresh() noexcept;
  void invalidate_vector_preview() noexcept;
  [[nodiscard]] bool vector_preview_available_for_view() const noexcept;
  [[nodiscard]] VectorPreviewView vector_preview_view() const noexcept;
  [[nodiscard]] bool vector_preview_settled() const noexcept;
  void prepare_vector_preview();
  // Draws the completed preview frame over the composite, then (at deep zoom, with View >
  // Pixel Grid on) the pixel grid alone from the document pixels, since the frame covered
  // the composite's raster, grid included (docs/vector-preview.md, "Overlay order").
  bool draw_vector_preview(QPainter& painter, QRect exposed_rect);
  void report_vector_preview_status(QString status, bool notice = false);
  // Dynamic Vector Preview through a Free Transform session (docs/vector-preview.md): a
  // single shape layer's session, without a pending warp or a raster mask, previews its
  // transformed path at view resolution between drags. The key (layer and the delta the
  // commit would apply) changes whenever the session does, which rebuilds the scene.
  [[nodiscard]] bool free_transform_vector_preview_possible() const;
  [[nodiscard]] std::optional<std::pair<LayerId, QTransform>> free_transform_vector_preview_key() const;
  // The document as the commit would leave it: the shape's vector data through the key's delta.
  [[nodiscard]] Document free_transform_vector_preview_document(const std::pair<LayerId, QTransform>& key) const;
  // The delta a commit applies to a shape layer's vector data (shape_free_transform_delta
  // fits an undistorted box to the path; a distorted one takes the session homography).
  [[nodiscard]] QTransform shape_layer_commit_delta(const Layer& layer) const;
  // True when a paint should keep showing the previous frame and let the async
  // refresh swap the new composite in, instead of blocking the paint on a full
  // recomposite: the cache is dirty, a same-size previous frame exists, no
  // explicit processing operation wants the overlay, and the document is at
  // overlay scale (kProcessingOverlayDirtyAreaThreshold - deliberately the
  // compile-time constant, so tests that force the overlay path via
  // PATCHY_PROCESSING_OVERLAY_MIN_PIXELS keep their blocking semantics).
  [[nodiscard]] bool should_defer_full_refresh_to_async() const noexcept;
  // First-paint variant for many-layer documents (kDeferFullRefreshMinLayers) and
  // very large canvases (kDeferFirstRenderMinPixels): no same-size previous frame
  // exists, so paint shows checkerboard plus the processing spinner while the async
  // composite runs, instead of blocking for seconds. Other pixel-huge documents keep
  // their historical synchronous first paint.
  [[nodiscard]] bool should_defer_first_render_to_async() const noexcept;
  // The document passes one of those two gates.
  [[nodiscard]] bool first_render_runs_in_background() const noexcept;
  // Whether that first-render wait is currently on screen (drives the spinner
  // overlay and its animation timer without any stored state to go stale).
  [[nodiscard]] bool first_render_spinner_active() const noexcept;
  [[nodiscard]] std::vector<RenderedDocumentPatch> render_document_patches_with_processing(
      const QRegion& document_region, const std::vector<std::pair<LayerId, Rect>>& layer_bounds,
      bool force_processing_wait, const StrokePatchWindows& windows = kNoStrokePatchWindows,
      const Document* source = nullptr);
  [[nodiscard]] bool dirty_region_should_use_processing_wait(const QRegion& document_region) const noexcept;
  void refresh_render_cache_rect(QRect document_rect);
  void refresh_render_cache_region(const QRegion& document_region,
                                   const StrokePatchWindows& windows = kNoStrokePatchWindows);
  bool patch_render_cache_rect(QRect document_rect, const QImage& partial);
  bool patch_render_cache_patches(const std::vector<RenderedDocumentPatch>& patches);
  void invalidate_display_mip_cache() noexcept;
  // Whether a full invalidation leaves the frame on screen while the recomposite runs in
  // the background (the documents should_defer_full_refresh_to_async defers). The frame's
  // display mips then stay with it: the image they were built from has not changed, and
  // rebuilding them for a frame about to be replaced held the GUI thread for 190 ms at
  // 19 Mpx and 500 ms at 48 Mpx after every such change (GitHub #714 follow-up). Whatever
  // next writes render_cache_ (a synchronous render, the background frame, a patch)
  // invalidates or patches the mips itself.
  [[nodiscard]] bool stale_frame_stays_on_screen() const noexcept;
  void patch_display_mip_cache(const std::vector<RenderedDocumentPatch>& patches);
  void refresh_curves_clipping_preview();
  void ensure_move_base_cache();
  bool request_move_preview();
  // Auto-nesting during a Move drag (docs/artboards.md, "Fast paths"): the re-parenting
  // the release will apply at `delta`, the document the live patches render from (the
  // re-nested copy, cached while the moves stay the same), the rect the proxy blit clips
  // to (the artboard the moving content lands in, nullopt for none or a mixed set), and
  // whether the proxy can stand in at all (every artboard composites plainly).
  [[nodiscard]] std::vector<ArtboardNestMove> move_nest_moves_for_delta(QPoint delta) const;
  [[nodiscard]] const Document& move_patch_source(const Document& base, int level, QPoint delta);
  // `base`, or a copy of it with moving_masks_ placed at `delta`. One copy per drag and
  // source; a new delta only re-places the masks.
  [[nodiscard]] const Document& moved_masks_source(const Document& base, int level, QPoint delta);
  void reset_move_preview_sources() noexcept;
  [[nodiscard]] std::optional<QRect> move_proxy_clip_document_rect(QPoint delta) const;
  [[nodiscard]] bool move_proxy_allowed_for_artboards() const;
  // `source` with every artboard that owns a moving layer turned into a plain group: the
  // proxy snapshot then holds the moving content without paper or clip.
  [[nodiscard]] Document move_proxy_snapshot_source(const Document& source) const;
  void set_move_preview_requested(bool requested);
  bool should_prepare_move_preview_async() const noexcept;
  void cancel_move_preview() noexcept;
  // True while the worker in flight was started for exactly this selection (sorted ids) at
  // the current composite level and nothing has cancelled it since.
  [[nodiscard]] bool move_preview_worker_serves(const std::vector<LayerId>& sorted_ids) const;
  // Deferred Move commit (see mouseReleaseEvent and the MoveCommitJob members).
  [[nodiscard]] bool can_hold_move_commit_preview(QPoint commit_delta) const noexcept;
  void arm_move_commit_hold(QPoint commit_delta);
  void clear_move_commit_hold() noexcept;
  void start_move_commit_job(const QRegion& document_region, bool lands_superseded = false);
  // `rendered` is what the worker rendered for `generation`: a superseded render lands
  // from it (MoveCommitJob::lands_superseded). The current job lands from its future.
  void finish_move_commit_job(std::uint64_t generation,
                              std::shared_ptr<const std::vector<RenderedDocumentPatch>> rendered = nullptr);
  void cancel_move_commit_job() noexcept;
  void wait_for_move_commit_job();
  // Brush realign job (see the BrushRealignJob members).
  [[nodiscard]] bool brush_realign_runs_in_background(std::int64_t silhouette_area) const noexcept;
  void start_brush_realign_job(LayerId layer, const QRegion& silhouette, const QRegion& patched_here,
                               std::vector<StrokePatchWindows::GroupBase> group_bases = {});
  void finish_brush_realign_job(std::uint64_t generation);
  // Returns the regions the job would have refreshed.
  QRegion cancel_brush_realign_job();
  // `process_events` waits as wait_for_move_commit_job does, behind the processing
  // overlay; without it the call blocks, for callers that are mid-change.
  void wait_for_brush_realign_job(bool process_events);
  void clear_move_base_cache() noexcept;
  // Builds the once-per-drag snapshot of ONLY the moving subtree (intra-set
  // blending, clip runs, and styled ancestor folders baked in), downscaled to
  // kMoveProxyMaxPixels when needed. Returns false when no snapshot can back a
  // proxy preview (empty/oversized/failed render) so the caller falls back to
  // the dashed outline.
  [[nodiscard]] bool ensure_move_proxy_image();
  void clip_painter_to_transform_artboard(QPainter& painter) const;
  [[nodiscard]] QRect move_proxy_dirty_rect(QPoint old_delta, QPoint new_delta) const;
  void clear_move_proxy() noexcept;
  // Hash of the sorted moving-layer ids and the composite level; keys the
  // persistent slow-frame latch (see move_live_frame_slow_).
  [[nodiscard]] std::uint64_t move_live_latch_key() const;
  void reset_move_live_latch() noexcept;
  // Retention of the move base cache + proxy snapshot across consecutive
  // drags of the SAME selection: the base excludes the moving set entirely
  // (so its pure translation cannot invalidate it) and the proxy content
  // translates rigidly with the commit. retain_move_preview_caches runs on
  // the release routes that change nothing else (precommit-patch success or
  // zero delta); every external document change funnels through
  // invalidate_retained_move_caches, which defers to the release when a drag
  // is active (mid-drag clears would strand the in-flight proxy blit).
  void retain_move_preview_caches(const std::vector<LayerId>& committed_ids, QPoint committed_delta,
                                  bool proxy_content_complete);
  void clear_retained_move_caches() noexcept;
  void invalidate_retained_move_caches() noexcept;
  // PREVIEW-ONLY scaled document for display-resolution compositing: built
  // lazily per level, kept across drags, dropped on any document change.
  // Returns nullptr when level < 1 or the document is unavailable.
  [[nodiscard]] Document* preview_scaled_document_for_level(int level);
  void clear_preview_scaled_document() noexcept;
  // After a move commit whose release patched the render cache (keeping the
  // scaled document alive), refit the scaled copies of the committed layers to
  // their new positions; a later proxy snapshot renders them without bounds
  // overrides, so stale positions showed old content.
  void retarget_preview_scaled_for_committed_move(const std::vector<LayerId>& committed_ids);
  [[nodiscard]] const QImage& display_image_for_zoom();
  [[nodiscard]] const QImage& curves_clipping_display_image_for_zoom();
  [[nodiscard]] const QImage& move_base_display_image_for_zoom();
  [[nodiscard]] const QImage& warp_base_display_image_for_zoom();
  [[nodiscard]] QColor compose_document_pixel(std::int32_t x, std::int32_t y) const;
  // The displayed composite over `area` (inside the document), like compose_document_pixel.
  [[nodiscard]] QImage compose_document_rect(QRect area) const;
  void draw_checkerboard(QPainter& painter, const QRectF& rect, QRect exposed_rect) const;
  // The upright overlay frame (docs/view-navigation-rotation.md). Rect-based overlays
  // (transform and crop boxes, artboard frames, drag rectangles) and their hit-tests
  // compute as if the view were upright; the painter turns that frame about pan_ onto
  // the rotated screen, and screen points enter it through upright_overlay_point. While a
  // scope is open view_transform() reports angle 0. No-op while the view is upright.
  class UprightOverlayScope {
   public:
    explicit UprightOverlayScope(const CanvasWidget& canvas, QPainter* painter = nullptr);
    ~UprightOverlayScope();
    UprightOverlayScope(const UprightOverlayScope&) = delete;
    UprightOverlayScope& operator=(const UprightOverlayScope&) = delete;

   private:
    const CanvasWidget& canvas_;
    QPainter* painter_{nullptr};
    bool active_{false};
  };
  // Rotation or flip: the view is not the plain upright one (outside any scope).
  [[nodiscard]] bool view_turned() const noexcept {
    return view_rotation_degrees_ != 0.0 || view_flipped_horizontally_ || view_flipped_vertically_;
  }
  // Exactly one flip: the view shows every turn reversed (a mirror). Both flips are a half turn.
  [[nodiscard]] bool view_mirrored() const noexcept { return view_flipped_horizontally_ != view_flipped_vertically_; }
  // The flips as one value for cache keys: 1 horizontal, 2 vertical.
  [[nodiscard]] int view_flip_key() const noexcept {
    return (view_flipped_horizontally_ ? 1 : 0) | (view_flipped_vertically_ ? 2 : 0);
  }
  // The user's angle and flips together, about the view area's center (set_view_rotation's pivot).
  void set_view_turn(double user_degrees, bool flip_horizontal, bool flip_vertical);
  // The view's turn alone (zoom 1, no pan): the rotation, mirrored first while flipped.
  [[nodiscard]] CanvasViewTransform view_turn() const noexcept;
  // Upright frame -> screen (identity while upright).
  [[nodiscard]] QTransform upright_overlay_to_widget() const;
  // A screen point in the upright frame; unchanged while upright or inside a scope.
  [[nodiscard]] QPointF upright_overlay_point(QPointF widget_point) const;
  [[nodiscard]] QPoint upright_overlay_point(QPoint widget_point) const;
  // The widget rect, or inside a scope the upright-frame bounds of what the screen shows
  // (culls and shields drawn in the frame use it instead of rect()).
  [[nodiscard]] QRect overlay_view_rect() const;
  [[nodiscard]] QRect overlay_exposed_rect(QRect exposed_rect) const;
  void begin_rotate_view_drag(QPointF widget_position);
  void update_rotate_view_drag(QPointF widget_position, Qt::KeyboardModifiers modifiers);
  void end_rotate_view_drag(bool cancel);
  void draw_rotate_view_compass(QPainter& painter) const;
  // Rotated-view drawing (canvas_widget_render_rotated.cpp, docs/view-navigation-rotation.md).
  // The upright view never calls these; paintEvent keeps its axis-aligned path for it.
  void paint_rotated_document(QPainter& painter, QRect exposed_rect, bool draw_transform_overlay,
                              bool draw_warp_overlay);
  void draw_rotated_checkerboard(QPainter& painter, const QRectF& document_rect, QRect exposed_rect) const;
  void draw_rotated_canvas_backdrop(QPainter& painter, QRect exposed_rect) const;
  void draw_rotated_tiling_preview(QPainter& painter, QRect exposed_rect);
  void draw_rotated_grid_overlay(QPainter& painter, QRect exposed_rect) const;
  void draw_rotated_document_border(QPainter& painter) const;
  // `image` stretched over `document_rect` under the current view, any rotation.
  void draw_image_over_document_rect(QPainter& painter, const QRectF& document_rect, const QImage& image) const;
  // The image a full-document draw of `image` shows at the current zoom: its display
  // mip below 100% for the caches that keep one, otherwise the image itself.
  [[nodiscard]] const QImage& display_source_for_zoom(const QImage& image);
  void draw_deep_zoom_image(QPainter& painter, const QImage& image, QRect exposed_rect) const;
  // The deep-zoom renderer for the document pixels of document_rect held in `image`:
  // one deep_zoom_raster blit of the exposed part, pixel grid included. With `grid_only`
  // it blits the grid lines alone (transparent elsewhere) over whatever is already drawn.
  void draw_deep_zoom_pixels(QPainter& painter, const QImage& image, QRect document_rect, QRect exposed_rect,
                             bool grid_only = false) const;
  // Seamless tiling mode internals (canvas_widget_render.cpp). tiling_ghosts_visible is
  // the cheap gate; tiling_direct_offsets returns the wrap offsets whose ghost tiles
  // intersect widget_rect, or an EMPTY vector when there are more than the direct-draw
  // limit (callers then use the textured-fill path / a full-widget update).
  [[nodiscard]] bool tiling_ghosts_visible(QRect widget_rect) const;
  [[nodiscard]] std::vector<QPoint> tiling_direct_offsets(QRect widget_rect) const;
  void draw_tiling_preview(QPainter& painter, const QRectF& target_rect, bool pixel_aligned_view,
                           QRect exposed_rect);
  [[nodiscard]] QPoint shape_constrained_current() const;
  void draw_shape_preview(QPainter& painter, QRect exposed_rect);
  // Shape-mode live preview with the actual fill/stroke appearance; returns
  // false when the tool/geometry has no appearance form (caller falls back).
  bool draw_shape_appearance_preview(QPainter& painter, const ShapePreviewAppearance& appearance);
  // The geometry a shape-tool drag commits, in widget coordinates (empty when
  // the tool has none yet); line_weight is the Line tool's band width.
  [[nodiscard]] QPainterPath shape_drag_preview_path(double line_weight) const;
  // A path-committing drag's preview: the outline in the path overlay accent.
  void draw_path_preview_outline(QPainter& painter, const QPainterPath& outline) const;
  void draw_drag_size_readout(QPainter& painter) const;
  void draw_transform_drag_readout(QPainter& painter) const;
  // The readout sits outside the bounded drag repaints, so its old and new rects
  // join them explicitly; release/cancel clear the last rect. Painting also adds
  // its rect, so a readout first shown by a full repaint (a Move-tool handle
  // press that starts Free Transform) is cleared too (GitHub issue 352).
  void update_drag_readout_region();
  void clear_drag_readout();
  [[nodiscard]] std::optional<QRectF> moving_layers_readout_base_rect() const;
  void draw_text_rect_preview(QPainter& painter) const;
  void draw_zoom_preview(QPainter& painter) const;
  void draw_selection_overlay(QPainter& painter) const;
  void draw_free_transform(QPainter& painter) const;
  void draw_transform_controls(QPainter& painter, QRectF document_rect, double angle_degrees) const;
  // The dashed box alone, with the rotate stem when `include_rotate`: the part of the
  // transform controls under the handle squares.
  void draw_transform_frame(QPainter& painter, QRectF document_rect, double angle_degrees,
                            bool include_rotate) const;
  // The filled handle squares alone (no box, no rotate stem); shared by the
  // transform controls and the marquee resize handles.
  void draw_transform_handle_squares(QPainter& painter, QRectF document_rect, double angle_degrees,
                                     bool include_rotate) const;
  void draw_move_transform_controls(QPainter& painter) const;
  void draw_grid_overlay(QPainter& painter, const QRectF& target_rect, QRect exposed_rect) const;
  void draw_guides_overlay(QPainter& painter) const;
  void draw_rulers(QPainter& painter) const;
  // Document pixels per ruler unit along one axis (1 for Pixels; per-axis PPI through
  // the unit for physical units; extent/100 for Percent).
  [[nodiscard]] double ruler_pixels_per_unit(bool horizontal_axis) const noexcept;
  void show_ruler_unit_menu(QPoint global_position);
  void draw_processing_overlay(QPainter& painter) const;
  // canvas_widget_preview_points.cpp
  void draw_preview_point_handles(QPainter& painter) const;
  [[nodiscard]] bool press_preview_point_handle(QMouseEvent* event);
  [[nodiscard]] bool move_preview_point_handle(QMouseEvent* event, bool finished);
  // The marker a press at `widget_position` would grab (the topmost within reach), or -1.
  [[nodiscard]] int preview_point_handle_at(QPointF widget_position) const;
  // While markers are shown the canvas cursor is theirs: a hand over a marker or while
  // dragging one, an arrow elsewhere (the dialog locks the tool). False with no markers.
  bool apply_preview_point_cursor();
  [[nodiscard]] bool preview_render_overlay_visible() const;
  void show_processing_overlay(QString message = {});
  void hide_processing_overlay();
  void update_tool_cursor();
  // The modifiers a hover cursor answers to: those of the key or move event being handled
  // (hover_modifier_override_), else the live keyboard.
  [[nodiscard]] Qt::KeyboardModifiers hover_modifiers() const;
  // The selection changed, perhaps under a resting pointer: re-applies the cursor of a tool that
  // asks the selection what a press does, and grays or ungrays the brush panel's commands.
  void refresh_after_selection_change();
  // Applies the mode-badged cursor for the active selection tool; returns false
  // for non-selection tools so the caller can fall through.
  bool apply_selection_cursor_for_mode(SelectionMode mode);
  // Applies the magnifier cursor for the zoom tool, badged with a + (zoom in)
  // or - (zoom out, when Alt is held).
  void apply_zoom_cursor(bool zoom_out);
  [[nodiscard]] QPoint document_position(const QPoint& widget_position) const;
  [[nodiscard]] QPointF document_position_f(QPointF widget_position) const;
  // The fractional stroke point under a widget point, and back. Stroke points are pixel
  // indices: the core brushes center a dab at index n on pixel n's center (n + 0.5 in
  // document coordinates), so a drag dab sits on the pointer like the click dab.
  [[nodiscard]] QPointF stroke_position_f(QPointF widget_position) const;
  [[nodiscard]] QPointF widget_position_for_stroke_point(QPointF stroke_point) const;
  [[nodiscard]] QPoint widget_position(const QPoint& document_position) const;
  [[nodiscard]] QPoint snapped_document_point(QPoint point) const;
  // The same snap with the winning lines, for the drags that show them (GitHub issue 864).
  // An axis given a center anchor (the drawn shape's fixed corner, a line's other end, a
  // box's opposite side) also tests the center between it and the point, (anchor + point)
  // / 2, against the same lines; it is always tested, whatever was pressed, and wins only
  // when strictly nearer its line than the point is (docs/legal-constraints-interface.md,
  // "Shape drag points"). Then the point is 2 * line - anchor on whole pixels.
  [[nodiscard]] PointSnapResult snapped_document_point_with_matches(
      QPoint point, std::optional<double> center_anchor_x = std::nullopt,
      std::optional<double> center_anchor_y = std::nullopt) const;
  // Layers a pending Free Transform session owns: their pre-session edges are
  // not snap targets for the session's own drags.
  [[nodiscard]] std::vector<LayerId> free_transform_snap_exclude_ids() const;
  [[nodiscard]] QPointF snapped_document_point_f(QPointF point) const;
  // Every enabled snap target except the grid, in the order guides, document,
  // selection, layers (the tie-break order every snap path shares). Layers
  // whose id is in `exclude_ids` (the moving set) contribute nothing.
  void collect_snap_candidates(const std::vector<LayerId>& exclude_ids, std::vector<SnapCandidate>& x_candidates,
                               std::vector<SnapCandidate>& y_candidates) const;
  void append_snap_target_candidates(std::vector<double>& x_candidates,
                                     std::vector<double>& y_candidates) const;
  [[nodiscard]] QPoint snapped_rect_delta(QRect source_rect, QPoint raw_delta) const;
  [[nodiscard]] QPoint snapped_marquee_current_point(QPoint anchor, QPoint current) const;
  [[nodiscard]] QPoint snapped_move_delta(QPoint raw_delta) const;
  // `exact_only` (Ctrl held, below) keeps `raw_delta` and reports only the lines a
  // source feature already sits on, so their guides show without any pull.
  [[nodiscard]] MoveSnapResult snapped_move_delta_with_matches(QPoint raw_delta, bool exact_only = false) const;
  // Ctrl (Cmd on macOS) held in a Move tool drag turns snapping off for that move
  // (GitHub issue 843), read from each event's own modifiers; the guides of exact
  // line-ups still show. Only the Move tool itself: where Ctrl is what makes another
  // tool's drag a move, it snaps as before.
  [[nodiscard]] bool move_tool_drag_skips_snap(Qt::KeyboardModifiers modifiers) const noexcept;
  // The scan behind it, shared with the whole-shape drag (docs/alignment.md): both
  // edges and the center of every source rect (document space, at a zero delta)
  // against the snap targets, `exclude_ids` left out. `whole_pixel_delta` rounds
  // the result for layers; shapes keep the exact landing. `exact_only` matches only
  // lines at zero distance and returns `raw_delta` unchanged (GitHub issue 843).
  [[nodiscard]] RectSnapResult snapped_rects_delta_with_matches(const std::vector<QRectF>& source_rects,
                                                                const std::vector<LayerId>& exclude_ids,
                                                                QPointF raw_delta, bool whole_pixel_delta,
                                                                bool exact_only = false) const;
  // Alignment-guide overlay bookkeeping (the drag-readout pattern: bounded
  // repaints over the previous and next widget rects, cleared on release).
  [[nodiscard]] QRect move_snap_guides_widget_rect() const;
  void update_move_snap_guides_region();
  void clear_move_snap_guides();
  // A snapped point's guides (GitHub issue 864): the matches an axis keeps, with the
  // drawn shape's extent as their source span, then the bounded repaint.
  void show_point_snap_guides(const PointSnapResult& snap, bool keep_x, bool keep_y, QRectF source_span);
  // The shape drawing drag's guides for its current point, kept on an axis only where the
  // drawn shape has its edge, end, vertex or center on the matched line.
  void update_shape_draw_snap_guides(const PointSnapResult& snap);
  // The fixed corner (or a line's start) whose midpoint with the drawing drag's point is the
  // drawn shape's center, while that holds: no Shift step or square, Fixed Ratio or Fixed
  // Size, no Alt from center (the center is then the press), no polygon.
  [[nodiscard]] std::optional<QPoint> shape_draw_center_snap_anchor() const;
  void draw_move_snap_guides(QPainter& painter) const;
  [[nodiscard]] int guide_at_widget_position(QPoint widget_position) const;
  // The guide a left press would take (the Move tool, or Ctrl held), or -1 where the press
  // is the tool's own. The press and the hover cursor both ask this.
  [[nodiscard]] int guide_press_index_at(QPoint widget_position, Qt::KeyboardModifiers modifiers) const;
  // Sets the cursor of such a press: the split cursor for a drag, the arrow on a locked guide
  // (a press only selects it). False where a press takes no guide.
  bool apply_guide_press_cursor(QPoint widget_position, Qt::KeyboardModifiers modifiers);
  [[nodiscard]] GuideOrientation guide_orientation_from_ruler(QPoint widget_position) const noexcept;
  [[nodiscard]] bool widget_position_in_ruler(QPoint widget_position) const noexcept;
  // Over either ruler or their shared corner: guides are neither grabbed nor kept there.
  [[nodiscard]] bool over_ruler_bars(QPoint widget_position) const noexcept;
  void clear_guide_selection() noexcept;
  void begin_guide_drag(int guide_index, QPoint widget_position);
  void begin_new_guide_drag(QPoint widget_position);
  void update_guide_drag(QPoint widget_position, Qt::KeyboardModifiers modifiers);
  void finish_guide_drag(QPoint widget_position, Qt::KeyboardModifiers modifiers);
  void cancel_guide_drag();
  // The split cursor across the dragged guide's axis, for the whole drag (GitHub issue 472).
  void apply_guide_drag_cursor();
  [[nodiscard]] bool document_contains(QPoint point) const noexcept;
  [[nodiscard]] bool selection_allows(QPoint point) const noexcept;
  [[nodiscard]] bool selection_clips_grayscale_edits() const noexcept;
  [[nodiscard]] Layer* active_pixel_layer() const noexcept;
  [[nodiscard]] LayerMask* active_layer_mask() const noexcept;
  [[nodiscard]] bool editing_layer_mask() const noexcept;
  [[nodiscard]] bool smart_filter_mask_pixels_are_valid(const PixelBuffer& pixels) const noexcept;
  [[nodiscard]] DocumentChannel* active_document_channel() const noexcept;
  [[nodiscard]] const DocumentChannel* active_document_channel_const() const noexcept;
  struct GrayscaleEditTarget {
    PixelBuffer* pixels{nullptr};
    QRect bounds;
  };
  [[nodiscard]] std::optional<GrayscaleEditTarget> active_grayscale_edit_target(QRect required_rect = {});
  // Whether the target holds the selection itself or its opposite; `outside` is its value
  // beyond its bounds.
  [[nodiscard]] bool grayscale_target_is_selection(const GrayscaleEditTarget& target, std::uint8_t outside) const;
  [[nodiscard]] bool editing_grayscale_target() const noexcept;
  void refresh_mask_display_image(QRegion document_region);
  // The mask/channel display overlay image, refreshed when stale, or nullptr when none shows.
  [[nodiscard]] const QImage* mask_display_overlay_image();
  void draw_type_mask_overlay(QPainter& painter, const QRectF& target_rect);
  void draw_mask_display_overlay(QPainter& painter, const QRectF& target_rect, bool pixel_aligned_view,
                                 QRect pixel_aligned_target_rect);
  // The red of the mask a gradient drag is previewed with, which stands in for the display
  // overlay inside its document rect; nullptr when no such preview is up.
  [[nodiscard]] const RenderedDocumentPatch* gradient_mask_overlay_preview() const noexcept;
  [[nodiscard]] bool active_layer_locks_transparent_pixels() const noexcept;
  [[nodiscard]] bool active_layer_locks_image_pixels() const noexcept;
  // The active layer is an adjustment Patchy only keeps: its pixels are refused to every tool
  // (adjustment_placeholder_pixels_message), its mask is not.
  [[nodiscard]] bool active_layer_is_adjustment_placeholder() const;
  [[nodiscard]] bool active_layer_locks_position() const noexcept;
  [[nodiscard]] bool layer_effectively_locks_image_pixels(const Layer& layer) const noexcept;
  [[nodiscard]] bool layer_effectively_locks_position(const Layer& layer) const noexcept;
  void show_layer_pixels_locked_message() const;
  void show_layer_position_locked_message() const;
  void show_edit_locked_message() const;
  // True when the edit lock lets the active selection tool through
  // (set_selection_edits_allowed_while_locked).
  [[nodiscard]] bool selection_tool_passes_edit_lock() const noexcept;
  [[nodiscard]] Layer* topmost_pixel_layer_at(QPoint document_point, bool require_visible_pixel,
                                              bool skip_locked) const noexcept;
  [[nodiscard]] Layer* topmost_move_layer_at(QPoint document_point, bool skip_locked) const noexcept;
  // Only the first, pixel-precise pass of topmost_move_layer_at, locked layers included.
  [[nodiscard]] Layer* topmost_visible_move_layer_at(QPoint document_point) const noexcept;
  [[nodiscard]] Layer* topmost_text_layer_at(QPoint document_point) const noexcept;
  void activate_layer(Layer& layer);
  void request_layer_selection(std::vector<LayerId> layer_ids, LayerId active_id);
  // Escape with nothing to cancel, and Move-tool empty clicks/rectangles:
  // clear the layer selection and the active layer (no history entry).
  void request_layer_deselection();
  // For a tool that needs a layer: with no active layer, a one-layer
  // document's only layer becomes the selection instead of the gesture
  // being refused (MainWindow::select_only_layer_if_none_active's twin).
  void select_only_layer_if_none_active();
  // Move-tool section of the canvas context menu (canvas_widget_move.cpp):
  // the hit leaf layers under the pointer. Returns whether any entry was added.
  bool add_move_layer_menu_entries(QMenu& menu, QPoint widget_point);
  // Backdrop-color section of the canvas context menu, for a click outside the document.
  void add_backdrop_color_menu_entries(QMenu& menu);
  // A Free Transform, Transform Selection, Warp or path transform is open: its canvas context
  // menu holds the session's own commands alone.
  [[nodiscard]] bool transform_session_owns_context_menu() const noexcept;
  // A right-click now opens the brush settings menu (GitHub issue 734): a footprint painting
  // tool, outside a transform session.
  [[nodiscard]] bool right_click_opens_brush_menu() const;
  // The popup menu only; close_brush_panel() closes the brush settings.
  void close_canvas_context_menu();
  // The brush panel's rows follow a brush setting that changed here.
  void notify_brush_panel();
  // A stroke has started: closes the brush settings if they are set to ("Auto close when you
  // draw"). A press that paints nothing (a locked layer, a sampled color) never gets here.
  void close_brush_panel_for_stroke();
  // Canvas context menus are never deleted while the click that picked an entry is still
  // being dispatched (see show_canvas_context_menu). A hidden menu is retired here and
  // reaped later, once its pick has finished or at the next menu at the same loop level.
  void retire_canvas_context_menu(QMenu* menu);
  void reap_retired_context_menus();
  // `duplicate_roots` non-empty: an Alt press (GitHub issue 69); the first
  // drag frame asks move_duplicate_requested_callback_ to copy those roots and
  // then drags the copies.
  // `mask_ids`: the layers whose masks the move carries (movable_layer_ids).
  void begin_move_drag(const std::vector<LayerId>& layer_ids, QPoint document_point, QPoint widget_point,
                       std::vector<LayerId> duplicate_roots = {}, const std::vector<LayerId>& mask_ids = {});
  // minimum_view_zoom()/kMaxZoom bound the VIEW zoom; this clamps a logical scale to them.
  [[nodiscard]] double clamp_logical_zoom(double logical_zoom) const noexcept;
  void begin_move_layer_selection(QMouseEvent* event, const Layer* clicked_layer, bool rectangle_allowed);
  // The layer a Move-tool click on `leaf` selects under the Auto-Select target.
  // `favor_selected` (plain presses, the hover outline): under Group, a layer
  // on the way from the outermost group down to `leaf` that is itself selected
  // is the target, the outermost such one (GitHub issue 703).
  [[nodiscard]] const Layer* auto_select_target_layer(const Layer* leaf, bool favor_selected = false) const;
  struct MoveSelectionCandidate {
    LayerId target{};
    QRectF bounds;  // the leaf's Move rect
  };
  // Every leaf a selection rectangle can pick, with the target it selects; one
  // walk of the tree on cached Move rects (no pixel work once they are cached).
  [[nodiscard]] std::vector<MoveSelectionCandidate> collect_move_selection_candidates() const;
  // The targets whose leaves intersect `box` (document space, already clipped to
  // the document), deduplicated in candidate order.
  [[nodiscard]] static std::vector<LayerId> move_selection_matches(
      const std::vector<MoveSelectionCandidate>& candidates, const QRectF& box);
  // The rectangle's document box clipped to the document (where the release
  // matches), empty when it lies wholly on the pasteboard.
  [[nodiscard]] QRectF move_layer_selection_box(QPointF anchor_document, QPointF current_document) const;
  void update_move_layer_selection_preview();
  // A leaf's Move rect, or for a group the union of its visible leaves' rects:
  // the dashed outline the hover and the rectangle pre-selection draw.
  [[nodiscard]] std::optional<QRect> move_target_outline_bounds(const Layer& layer) const;
  bool update_move_layer_selection(QMouseEvent* event);
  void finish_move_layer_selection(QMouseEvent* event);
  void cancel_move_layer_selection();
  void draw_move_layer_selection(QPainter& painter) const;
  [[nodiscard]] QRect move_layer_selection_widget_rect() const;
  [[nodiscard]] QPoint layer_position(const Layer& layer, QPoint document_point) const noexcept;
  [[nodiscard]] QRect widget_rect_for_document_rect(QRect document_rect) const;
  [[nodiscard]] QRectF widget_rect_for_document_rect(QRectF document_rect) const;
  // The widget rect to repaint after the displayed pixels of document_rect change: the
  // smooth display scale blends each pixel into its neighbours on screen.
  [[nodiscard]] QRect widget_repaint_rect_for_document_rect(QRect document_rect) const;
  bool begin_edit(QString label);
  // begin_edit's guards alone (the target takes pixel edits, with the same messages), with no
  // history entry and no snapshot: the press of a drag whose edit begins later (a pixel shape
  // that stays pending).
  [[nodiscard]] bool can_begin_edit(QString label);
  bool begin_edit_check_only_{false};
  // Called right after a successful begin_edit by the painting_ gestures: emits the
  // Begin history event and starts collecting the stroke's dirty rectangles. Also fires
  // the theme's "stroke-start" event (docs/theme-files-scripts.md).
  void capture_brush_gradient_bounds();
  void arm_paint_stroke_history();
  // Emits the Finish event with the collected bounds (no-op when not armed), and
  // "stroke-end" for a stroke that fired "stroke-start".
  void finish_paint_stroke_history();
  // The stroke's LayerGrowthReserve (docs/performance-strokes.md): opened by arm_paint_stroke_history
  // for a pixel layer smaller than the canvas, closed (the layer trimmed to its exact
  // growth) on release and by finish_paint_stroke_history, before the stroke is reported.
  void open_stroke_growth_reserve();
  void close_stroke_growth_reserve();
  // Painting across artboards (docs/artboards.md): a paint press on an artboard that does
  // not own the active layer makes that artboard's topmost paintable pixel layer active
  // instead of painting where its own artboard clips the paint away. Returns the artboard
  // when it has no such layer: add_paint_layer_on_artboard, called right after begin_edit
  // (inside the stroke's undo step), gives it an empty one.
  [[nodiscard]] std::optional<LayerId> retarget_paint_to_clicked_artboard(QPoint document_point);
  void add_paint_layer_on_artboard(std::optional<LayerId> artboard_id);
  [[nodiscard]] CanvasTool effective_tool_for_input() const noexcept;
  void clear_brush_stroke_tracking() noexcept;
  void begin_axis_constrained_stroke(QPointF document_point) noexcept;
  void reset_axis_constrained_stroke() noexcept;
  [[nodiscard]] QPointF axis_constrained_stroke_point(QPointF document_point,
                                                      Qt::KeyboardModifiers modifiers) noexcept;
  [[nodiscard]] QPoint axis_constrained_stroke_point(QPoint document_point,
                                                     Qt::KeyboardModifiers modifiers) noexcept;
  [[nodiscard]] QPoint axis_constrained_move_delta(QPoint raw_delta,
                                                   Qt::KeyboardModifiers modifiers) noexcept;
  // One sample of a paint stroke (Brush, Eraser, Clone, Healing, Smudge, the
  // local adjustment brushes, Mixer): stamps from the previous sample to this
  // one and returns the document rect it wrote.
  QRect advance_paint_stroke(QPoint document_point, QPointF document_point_f, Qt::KeyboardModifiers modifiers,
                             CanvasTool effective_tool);
  // One position of a paint or Selection Brush stroke that reached the canvas folded into, or
  // recorded before, the move being applied. A pen's brings the sample it was made with, so
  // each dab keeps its own pressure, tilt and rotation; a mouse's has none.
  struct StrokeInputPoint {
    QPointF position;
    std::optional<PenInputSample> pen{};
  };
  [[nodiscard]] std::vector<StrokeInputPoint> coalesced_stroke_positions(const QMouseEvent& event);
  // The positions recorded before the move being replayed (drag_keeps_every_point), taken once;
  // none for a move applied as it came.
  [[nodiscard]] std::vector<StrokeInputPoint> replayed_drag_positions();
  // Keeps queued X11 motion uncompressed exactly while painting_ is set.
  void sync_stroke_input_compression();
  void begin_brush_smoothing(QPointF document_point) noexcept;
  void reset_brush_smoothing() noexcept;
  // Stroke Smoothing (the taut-leash stabilizer). It applies between the axis
  // constraint and the always-on midpoint smoother, for Brush/Mixer/Eraser
  // strokes only; smoothing 0 never consults it (exact pass-through).
  [[nodiscard]] static bool tool_uses_stroke_stabilizer(CanvasTool tool) noexcept;
  [[nodiscard]] double stroke_stabilizer_leash_radius() const noexcept;
  void begin_stroke_stabilizer(QPointF document_point, CanvasTool effective_tool);
  [[nodiscard]] QPointF stabilized_stroke_point(QPointF constrained_point, CanvasTool effective_tool);
  [[nodiscard]] QRect stroke_leash_overlay_rect() const;
  void invalidate_stroke_leash_overlay();
  void draw_stroke_leash_overlay(QPainter& painter) const;
  // Painting tools where Shift+click extends the previous stroke with a straight
  // segment from its end point (Photoshop behaviour).
  [[nodiscard]] static bool tool_supports_shift_click_stroke_connect(CanvasTool tool) noexcept;
  // The Shift+click line preview (GitHub issue 445): while Shift alone is held over the
  // canvas with no stroke running, a thin line runs from the last stroke's end (the
  // anchor Shift+click connects from) to the pointer. Invalidation is old-union-new.
  [[nodiscard]] std::optional<QLineF> stroke_connect_preview_line() const;
  [[nodiscard]] QRect stroke_connect_preview_rect() const;
  void refresh_stroke_connect_preview();
  void track_stroke_connect_preview(QPoint widget_position, Qt::KeyboardModifiers modifiers);
  void set_stroke_connect_preview_modifiers(Qt::KeyboardModifiers modifiers);
  void hide_stroke_connect_preview();
  // Whether a press with `modifiers` paints with Alt's opposite tool (Dodge, Burn, Blur,
  // Sharpen), and whether the stroke being finished did.
  [[nodiscard]] bool press_alt_swaps(Qt::KeyboardModifiers modifiers) const noexcept;
  [[nodiscard]] bool stroke_end_is_alt_swapped() const noexcept;
  void draw_stroke_connect_preview(QPainter& painter) const;
  [[nodiscard]] QRect advance_smoothed_brush_stroke(QPointF document_point, bool erase);
  [[nodiscard]] QRect finish_smoothed_brush_stroke(QPointF document_point, bool erase);
  [[nodiscard]] QRect draw_smoothed_brush_curve(QPointF start, QPointF control, QPointF end, bool erase,
                                                bool stamp_endpoint = false);
  [[nodiscard]] double brush_stamp_spacing(const EffectiveBrushInput& brush) const noexcept;
  [[nodiscard]] bool brush_uses_dab_stroke(const EffectiveBrushInput& brush, bool erase) const noexcept;
  [[nodiscard]] QRect draw_brush_dab(QPointF point, bool erase, EditOptions& options);
  // A procedural dab through the stroke compositor without per-pixel callbacks, its rows fanned
  // out over threads when big (GitHub issue 677). Nullopt when options need core paint_brush_dab.
  [[nodiscard]] std::optional<QRect> draw_banded_brush_dab(QPointF point, bool erase, const EditOptions& options);
  // While a dab batch is open (one mouse move's samples, GitHub issue 677 follow-up), a dab
  // draw_banded_brush_dab could paint is only placed (its walk begun, so the layer grows in
  // order) and painted later with the others by flush_brush_dab_batch. False when the dab must
  // be painted now: no batch open, other options than the queued dabs', or core's path.
  [[nodiscard]] bool queue_batched_brush_dab(QPointF point, bool erase, const EditOptions& options);
  // Paints the queued dabs in one pass: every pixel's accumulated alpha steps through the dabs
  // in order, then the pixel is blended from the stroke-start snapshot once, which gives the
  // bytes painting them one by one gives (each blend depends only on the snapshot and the
  // final alpha). Returns each dab's dirty rect, in order.
  [[nodiscard]] std::vector<QRect> flush_brush_dab_batch();
  [[nodiscard]] QRect draw_brush_segment_with_dabs(QPointF from, QPointF to, bool erase,
                                                   const EffectiveBrushInput& brush,
                                                   bool stamp_endpoint);
  [[nodiscard]] float capped_stroke_coverage(std::int32_t x, std::int32_t y, float coverage,
                                             float source_alpha);
  [[nodiscard]] float accumulating_stroke_coverage(std::int32_t x, std::int32_t y,
                                                   float coverage, float opacity,
                                                   float flow);
  void install_brush_stroke_compositor(EditOptions& options, bool erase);
  void ensure_brush_stroke_layer_snapshot(LayerId layer_id, const Layer& layer);
  bool render_brush_stroke_pixel_deep(std::int32_t x, std::int32_t y, std::uint8_t* pixel, EditColor primary,
                                      EditColor secondary, bool lock_transparent_pixels, float target_alpha,
                                      bool erase) const;
  [[nodiscard]] std::array<std::uint8_t, 4> brush_stroke_original_pixel(std::int32_t x,
                                                                        std::int32_t y) const;
  [[nodiscard]] bool write_brush_stroke_pixel_from_snapshot(std::int32_t x, std::int32_t y,
                                                            std::uint8_t* pixel,
                                                            std::uint16_t channels,
                                                            EditColor primary,
                                                            EditColor secondary,
                                                            bool lock_transparent_pixels,
                                                            float coverage, bool erase,
                                                            const PaletteSnapContext* palette_snap);
  // write_brush_stroke_pixel_from_snapshot_blend with the accumulated alpha from
  // `accumulated_alpha_at(x, y)` (a float&): const, so band workers can run it, each through
  // its own StrokePixelMap::Cursor (GitHub issue 677).
  template <typename AccumulatedAlphaAt>
  [[nodiscard]] bool blend_brush_stroke_pixel_from_snapshot(AccumulatedAlphaAt&& accumulated_alpha_at,
                                                            std::int32_t x, std::int32_t y,
                                                            std::uint8_t* pixel, std::uint16_t channels,
                                                            EditColor primary, EditColor secondary,
                                                            bool lock_transparent_pixels, float coverage,
                                                            bool erase, float flow) const;
  [[nodiscard]] bool write_brush_stroke_pixel_from_snapshot_blend(std::int32_t x, std::int32_t y,
                                                                  std::uint8_t* pixel,
                                                                  std::uint16_t channels,
                                                                  EditColor primary,
                                                                  EditColor secondary,
                                                                  bool lock_transparent_pixels,
                                                                  float coverage, bool erase,
                                                                  float flow);
  [[nodiscard]] bool render_brush_stroke_pixel_from_snapshot_target(
      std::int32_t x, std::int32_t y, std::uint8_t* pixel, std::uint16_t channels,
      EditColor primary, EditColor secondary, bool lock_transparent_pixels, float target_alpha,
      bool erase) const;
  void observe_wet_edge_coverage(std::int32_t x, std::int32_t y, float coverage,
                                 EditColor primary);
  [[nodiscard]] QRect finalize_pending_wet_edges(QRect dirty);
  void begin_mixer_brush_stroke();
  [[nodiscard]] EditColor sample_mixer_pickup(double x, double y, int brush_size) const;
  [[nodiscard]] EffectiveBrushInput effective_brush_input() const noexcept;
  [[nodiscard]] patchy::BrushShape dab_stroke_brush_shape() const noexcept;
  [[nodiscard]] EditOptions current_brush_edit_options(const EffectiveBrushInput& brush) const;
  [[nodiscard]] QRect draw_brush_segment(QPointF from, QPointF to, bool erase,
                                         bool stamp_endpoint = false);
  [[nodiscard]] QRect draw_brush_segment(QPoint from, QPoint to, bool erase,
                                         bool stamp_endpoint = false);
  [[nodiscard]] QRect draw_brush_at(QPoint point, bool erase);
  [[nodiscard]] QRect draw_airbrush_dab(QPointF point);
  [[nodiscard]] bool run_airbrush_tick();
  // Stamps the first dab a Direction-controlled stroke still holds at its end (a click).
  [[nodiscard]] QRect finish_brush_tip_stroke(bool erase);
  void remember_held_first_dab_pen_sample(bool was_holding);
  [[nodiscard]] QRect draw_mask_brush_segment(QPointF from, QPointF to, bool erase);
  [[nodiscard]] QRect draw_mask_brush_segment(QPoint from, QPoint to, bool erase);
  [[nodiscard]] QRect draw_mask_brush_at(QPoint point, bool erase);
  [[nodiscard]] QRect smudge_brush_segment(QPoint from, QPoint to);
  [[nodiscard]] QRect local_adjustment_brush_segment(QPoint from, QPoint to);
  [[nodiscard]] QRect local_adjustment_brush_segment_deep(QPoint from, QPoint to);
  // Blur and Sharpen: per-dab fixed 3x3 steps that build up (GitHub #660 follow-up).
  [[nodiscard]] QRect blur_sharpen_brush_segment(QPoint from, QPoint to, CanvasTool operation);
  // Color Replacement and the Background Eraser: per-dab tolerance match against a sampled
  // color (GitHub issues 720 and 727). `erase` lowers alpha instead of painting the color.
  [[nodiscard]] QRect color_match_brush_segment(QPoint from, QPoint to, bool erase);
  // The selection and canvas limit of a color-match stroke on a layer at `layer_bounds`.
  [[nodiscard]] patchy::ColorMatchStroke::SelectionCoverage color_match_stroke_coverage(patchy::Rect layer_bounds);
  // The Magic Eraser's click on the active layer: the changed rect (document pixels).
  [[nodiscard]] QRect magic_erase_pixels(QPoint document_point, const MagicEraserOptions& options,
                                         const QColor& background);
  // Counts one toning or detail brush segment and its time (RenderCacheDiagnostics::toning_*).
  void count_toning_segment(std::chrono::steady_clock::time_point started) noexcept;
  // True while a Dodge, Burn or Sponge stroke has not yet moved its segment spacing from the
  // last painted point (GitHub #660; docs/performance-strokes.md).
  [[nodiscard]] bool toning_segment_waits_for_spacing(QPoint from, QPoint to) const;
  [[nodiscard]] bool smudge_segment_waits_for_spacing(QPoint from, QPoint to) const;
  void paint_toning_tail();
  // The operation a Dodge, Burn, Sponge, Blur or Sharpen stroke paints with: the tool, or
  // its opposite for a stroke that started with Alt held (GitHub #662).
  [[nodiscard]] CanvasTool local_adjustment_operation() const noexcept;
  [[nodiscard]] float local_adjustment_stroke_amount(CanvasTool operation) const noexcept;
  struct DodgeBurnStrokeTable;
  const DodgeBurnStrokeTable& dodge_burn_stroke_table(bool dodge);
  [[nodiscard]] QRect clone_brush_segment_deep(QPoint from, QPoint to);
  [[nodiscard]] PixelBuffer retouch_source_deep();
  void notify_clone_source_changed();
  // The clone source overlay (GitHub issue 424): whether it draws now, its widget rect
  // around the hovered brush, the drawing, and a repaint of where it was last drawn.
  [[nodiscard]] bool clone_overlay_active() const;
  [[nodiscard]] QPoint clone_overlay_center_widget() const;
  [[nodiscard]] QRect clone_overlay_widget_rect() const;
  void draw_clone_source_overlay(QPainter& painter) const;
  void invalidate_clone_overlay();
  // Alt held picks a new source, so the old source's overlay hides (GitHub issue 573).
  void set_clone_overlay_alt_held(bool held);
  // The Brush overlay (GitHub issue 517): one dab of the current tip in the foreground color
  // under the hovered brush, rendered once per tip, size, color and zoom into
  // brush_overlay_image_ and only blitted per repaint.
  [[nodiscard]] bool brush_overlay_active() const;
  // Show Outline is off and the Brush tool is active: no outline cursor or canvas outline.
  [[nodiscard]] bool brush_outline_hidden() const noexcept;
  [[nodiscard]] QPointF brush_overlay_center_widget() const;
  [[nodiscard]] QRect brush_overlay_widget_rect() const;
  void draw_brush_dab_overlay(QPainter& painter) const;
  void invalidate_brush_overlay();
  // Clone and Healing cursor feedback (GitHub issue 380): Alt shows the source cursor,
  // Ctrl the temporary Move, and a press that would be refused (no source yet, no
  // editable pixel layer) the not-allowed cursor; while painting, a small crosshair marks
  // the point the stroke samples.
  [[nodiscard]] bool retouch_source_tool_active() const noexcept;
  [[nodiscard]] bool retouch_press_would_refuse() const;
  void set_retouch_source_indicator(std::optional<QPoint> document_point);
  [[nodiscard]] QRect retouch_source_indicator_widget_rect(QPoint document_point) const;
  // Every painting tool's Ctrl (GitHub issues 380, 421, 423): the press starts the
  // temporary Move of the selected layers; a release that never dragged selects the
  // topmost layer with a visible pixel under the pointer instead. With copy (Ctrl+Alt, GitHub
  // issue 865 follow-up) the drag moves a copy of them, the Move tool's Alt-drag.
  void begin_paint_temporary_move(QMouseEvent* event, QPoint document_point, bool copy = false);
  void report_paint_temporary_move_refused();
  // The selection tools' temporary Move (GitHub issue 753): with the TemporaryMove key held
  // alone, a press inside the pixel selection runs the Move tool's selected-pixels drag
  // (begin_move_selected_pixels_drag) and any other press the painting tools' layer move.
  // Available only while nothing else owns the press: no selection gesture or trace in
  // progress, no transform session, no Quick Mask, no filter dialog lock, and not on a resize
  // handle of a committed marquee, which keeps its own grab. `ignoring_edit_lock` asks whether
  // the press would be that Move were there no dialog lock (the lock refuses it, GitHub issue 847).
  [[nodiscard]] bool selection_temporary_move_available(QPoint widget_position, bool ignoring_edit_lock = false) const;
  [[nodiscard]] bool selection_temporary_move_held(Qt::KeyboardModifiers modifiers) const noexcept;
  void begin_selection_temporary_move(QMouseEvent* event, QPoint document_point);
  void select_paint_layer_at(QPoint document_point);
  [[nodiscard]] bool begin_pattern_stamp_stroke(QPoint point);
  [[nodiscard]] QRect clone_brush_segment(QPoint from, QPoint to);
  [[nodiscard]] QRect clone_brush_stamp_segment(QPoint from, QPoint to);
  // The 8-bit Clone/Healing source filled on demand (GitHub #597 follow-up 3): a press
  // keeps what the source was taken from (the render cache it shares, or the active
  // layer as it was) and fills clone_source_cache_ tile by tile, so it copies no whole
  // image. take_clone_source_snapshot sets clone_source_cache_ at a press, lazy when the
  // source is the shared render cache (All Layers) or the active layer (Current Layer);
  // fill_clone_source_rect makes the source's pixels in `source_rect` valid;
  // fill_clone_source_for_destination does so for every source pixel the destination
  // pixels in `destination_rect` sample (bilinear taps included); end_lazy_clone_source
  // drops it with the source.
  void take_clone_source_snapshot();
  void fill_clone_source_rect(QRect source_rect);
  void fill_clone_source_for_destination(QRect destination_rect);
  void end_lazy_clone_source() noexcept;
  // Whether a stamp segment from `from` continues the stroke's previous one with the same
  // round brush (CloneSegmentRows, GitHub issue 597).
  [[nodiscard]] bool clone_stamp_continues_previous_segment(QPoint from, int radius,
                                                            const EffectiveBrushInput& brush) const noexcept;
  void remember_clone_stroke_segment_end(QPoint to, int radius, const EffectiveBrushInput& brush) noexcept;
  // The Healing Brush's heal, once on release (docs/healing.md "Classic Healing Brush"):
  // the stroke footprint (the per-pixel coverage the stamp recorded) is healed from the
  // gesture snapshot through the stroke's source offset plus the healing membrane of the
  // expired US 6587592 (core/heal_membrane.hpp) and written over the stroke-start pixels
  // by that coverage with the Mode. No patch search and no per-move heal or preview
  // (docs/legal-constraints-filters.md). Returns the written rect.
  [[nodiscard]] QRect finish_healing_brush_stroke();
  [[nodiscard]] QRect clone_brush_at(QPoint point);
  void draw_pixel(Layer& layer, QPoint document_point, QColor color, bool erase);
  [[nodiscard]] QRect draw_line(QPoint from, QPoint to, bool erase);
  [[nodiscard]] QRect draw_gradient(QPoint from, QPoint to);
  [[nodiscard]] GradientOptions current_gradient_options() const;
  [[nodiscard]] QRect draw_rectangle(QPoint from, QPoint to, bool erase);
  [[nodiscard]] QRect draw_ellipse(QPoint from, QPoint to, bool erase);
  // Pixels-mode shapes (GitHub issue 716): a rectangle or an ellipse on the active layer, by
  // the classic renderer or the styled one; and any path (Polygon, Custom Shape, a styled
  // rectangle) through the shape layer's renderer onto the layer or the grayscale target.
  [[nodiscard]] QRect draw_pixel_shape(QRect rect, patchy::ShapeKind kind, bool erase);
  [[nodiscard]] QRect draw_shape_path_pixels(const patchy::VectorPath& path, bool erase);
  // The pending pixel shape (canvas_widget_draw_tools.cpp; its handles ride the shape tools'
  // resize box, canvas_widget_shape_resize.cpp).
  struct PendingPixelShape;
  std::shared_ptr<PendingPixelShape> pending_pixel_shape_;
  bool pixel_shapes_stay_pending_{false};
  std::function<void()> pending_pixel_shape_changed_callback_;
  [[nodiscard]] bool tool_keeps_pixel_shapes_pending() const noexcept;
  void begin_pending_pixel_shape(CanvasTool tool, QRectF box, double polygon_angle);
  void set_pending_pixel_shape_box(QRectF box);
  void set_pending_pixel_shape_geometry(QRectF box, double angle_degrees);
  [[nodiscard]] patchy::VectorPath pending_pixel_shape_path(const PendingPixelShape& shape) const;
  [[nodiscard]] QRect paint_pending_pixel_shape(const PendingPixelShape& shape);
  void refresh_pending_pixel_shape_preview(PendingPixelShape& shape) const;
  void draw_pending_pixel_shape(QPainter& painter) const;
  [[nodiscard]] QRect pending_pixel_shape_widget_rect(QRectF box, double angle_degrees) const;
  // True on a channel, Quick Mask or a Smart Filter mask: the pending shape's grays are shown
  // through that target's own display (draw_shape_preview), as the drag that drew it was.
  [[nodiscard]] bool pending_pixel_shape_uses_channel_preview() const;
  void pending_pixel_shape_inputs_changed();
  [[nodiscard]] QRect flood_fill(QPoint start);
  [[nodiscard]] QRect shape_drag_rect(QPoint anchor, QPoint current) const;
  // Pen tool session (canvas_widget_vector_tools.cpp).
  [[nodiscard]] bool pen_click_closes_path(QPointF document_point) const;
  bool handle_pen_press(QMouseEvent* event, QPointF document_point);
  bool handle_pen_move(QMouseEvent* event, QPointF document_point);
  bool handle_pen_release(QMouseEvent* event);
  bool handle_pen_key(QKeyEvent* event);
  void draw_pen_overlay(QPainter& painter);
  // One hover classification shared by the pen's click editor and its cursor,
  // so what the cursor advertises and what a click does can never disagree.
  struct PenHoverHit {
    PenHoverAction action{PenHoverAction::Draw};
    std::pair<int, int> anchor{-1, -1};   // valid for Delete/Convert
    std::pair<int, int> segment{-1, -1};  // valid for Add
    double segment_t{0.5};                // valid for Add
  };
  [[nodiscard]] PenHoverHit pen_hover_hit(QPointF widget_point, QPointF document_point,
                                          Qt::KeyboardModifiers modifiers) const;
  // The unfiltered classification (what the point under the cursor IS);
  // pen_hover_hit narrows it by tool and the Auto Add/Delete option.
  [[nodiscard]] PenHoverHit pen_hover_hit_raw(QPointF widget_point, QPointF document_point,
                                              Qt::KeyboardModifiers modifiers) const;
  enum class PenEditMode { Auto, DrawOnly, AddOnly, DeleteOnly, ConvertOnly };
  [[nodiscard]] PenEditMode pen_edit_mode() const noexcept;
  [[nodiscard]] static PenHoverHit filter_pen_hit(PenHoverHit hit, PenEditMode mode) noexcept;
  // Applies the hit's Add/Delete/Convert edit to the target path; false for
  // Draw and Close. Shared by the pen click, the anchor tools, and the menu.
  bool apply_pen_hover_edit(const PenHoverHit& hit);
  // The path_point_command plan for `hit` (the context menu's press; null: the selection only).
  [[nodiscard]] std::optional<patchy::PathPointEditResult> plan_path_point_command(PathPointCommand command,
                                                                                   const PenHoverHit* hit) const;
  bool run_path_point_command(PathPointCommand command, const PenHoverHit* hit);
  void add_path_point_command_entries(QMenu& menu, const PenHoverHit& hit);
  // Weld on drag (GitHub #555): what releasing the snapped drag does (join two end points, merge
  // two neighbouring points, or only snap), its status hint, and the weld itself, inside the
  // drag's undo entry.
  struct PathWeld {
    enum class Kind { SnapOnly, Join, MergeNeighbours };
    Kind kind{Kind::SnapOnly};
    std::optional<patchy::PathPointEditResult> result;
  };
  [[nodiscard]] PathWeld plan_path_weld(const patchy::VectorPath& path) const;
  [[nodiscard]] QString path_weld_hint(const patchy::VectorPath& path) const;
  void weld_dragged_path_point();
  // Whether a plain click on a segment adds a point: Direct Select (or Path Select's Ctrl swap)
  // with an editable target; never the Pen's Ctrl latch.
  [[nodiscard]] bool direct_select_click_adds_point() const;
  // The Pen plus the Add/Delete/Convert anchor tools, which share its handlers.
  [[nodiscard]] bool pen_family_tool_active() const noexcept;
  // Returns the badge it applied (Draw while the arrow shows).
  PenHoverAction apply_pen_cursor(QPointF widget_point, Qt::KeyboardModifiers modifiers);
  // Status-bar hover hints. They emit only on the transition INTO an
  // actionable state (never back to plain hovering), so confirmations that
  // other code shows are not overwritten by mouse motion.
  void update_path_hover_hint(PenHoverAction action);
  enum class PathHoverTarget { None, Anchor, Handle, Segment, Fill };
  [[nodiscard]] PathHoverTarget path_hover_target_at(QPointF widget_point) const;
  void update_path_select_hover_hint(PathHoverTarget target);
  bool handle_pen_ctrl_press(QMouseEvent* event, QPointF document_point);
  // Ctrl with a shape tool acts as Path Select (GitHub issue 312).
  bool handle_shape_ctrl_press(QMouseEvent* event, QPointF document_point);
  // Move press with an unlinked vector mask targeted: drags the mask path alone.
  bool handle_move_vector_mask_press(QMouseEvent* event, QPointF document_point);
  // Hides `layer`'s effects for the path drag in progress when they are expensive to
  // redraw per move (layer_style_preview_is_expensive) and repaints the layer without
  // them. The drag's undo snapshot is taken before its first step, so history never sees
  // the hidden state. Returns whether it hid them now.
  bool draft_path_drag_effects(Layer& layer);
  // Shows the effects a path drag hid again and repaints them (release, cancel, tool
  // switch, document reset). No-op when none are hidden.
  void restore_path_drag_effects();
  // Re-rasterizes, once and from its final path, every shape layer a Path Select drag
  // moved by shifting its old raster (GitHub #678); see path_drag_raster_lag_.
  void finish_path_drag_rasters();
  void set_shape_ctrl_path_select(bool active);
  [[nodiscard]] int pen_session_anchor_at(QPointF widget_point) const;
  // Path editing (canvas_widget_vector_tools.cpp).
  [[nodiscard]] bool path_edit_tool_active() const noexcept;
  // Line, Rectangle, Ellipse, Polygon or Custom Shape.
  [[nodiscard]] bool shape_tool_active() const noexcept;
  // Whether the target path's outline draws with the current tool (GitHub issue 238): always
  // under a path tool; otherwise only while a Paths-panel row is targeted, and a shape layer's
  // own path only under a shape tool. View > Show > Target Path, Ctrl+H and a pen session still apply.
  [[nodiscard]] bool target_path_outline_tool_allows() const;
  // The tool the path-edit handlers should behave as: DirectSelect while the
  // Pen's Ctrl latch is held, PathSelect while a shape tool's Ctrl is, the
  // actual tool otherwise.
  [[nodiscard]] CanvasTool path_edit_tool() const noexcept;
  [[nodiscard]] patchy::Layer* path_edit_target_layer() const;
  // What owns the target path (vector mask, document path, text area, shape layer, or the
  // work path) with its id. The point selection is (subpath, anchor) indices into that one
  // path, so it is dropped the moment the owner changes (GitHub issue 248).
  [[nodiscard]] std::pair<int, std::uint64_t> path_edit_target_owner_key() const;
  void drop_point_selection_if_target_changed();
  // Path Select works on whole groups: every group with a selected anchor becomes fully
  // selected (a switch from Direct Select or the Pen's Ctrl latch).
  void expand_path_selection_to_groups();
  // A Path Select press on `group`: a plain press keeps a selection that already holds the
  // group (a drag moves every selected shape) and otherwise selects just it; Shift adds it,
  // or deselects it when it is already selected. False when the press deselected it.
  bool path_select_press_group(const patchy::VectorPath& path, int group, bool additive);
  // The topmost visible, editable shape layer whose anchor, outline or fill is
  // under the pointer: Path/Direct Select pick it as their target (GitHub issue 248).
  [[nodiscard]] patchy::Layer* topmost_path_pick_layer_at(QPointF widget_point) const;
  // What a Path/Direct Select press would retarget to (GitHub #521): the work path (or the
  // saved path targeted last) by its anchors or outline first, then the topmost shape layer,
  // then the document path's fill. Never the current target.
  struct PathPick {
    patchy::Layer* layer{nullptr};
    std::optional<DocumentPathId> document_path;
    [[nodiscard]] bool empty() const noexcept { return layer == nullptr && !document_path.has_value(); }
  };
  [[nodiscard]] PathPick path_pick_at(QPointF widget_point) const;
  // Document paths drawn as plain outlines under the path and shape tools while another path is
  // the target, so a shape layer pick never hides the work path (GitHub #521).
  [[nodiscard]] std::vector<const patchy::DocumentPath*> background_document_paths() const;
  // Makes the pick the target; true when the target is now the picked path.
  bool retarget_path_pick(const PathPick& pick);
  [[nodiscard]] bool document_path_outline_hit(const patchy::DocumentPath& path, QPointF widget_point) const;
  // The open subpath end point under the pointer on the target path, if any: its
  // subpath index and whether it is the subpath's first anchor (GitHub issue 248: a Pen
  // click there continues the path).
  [[nodiscard]] std::optional<std::pair<int, bool>> pen_open_endpoint_at(QPointF widget_point) const;
  // Ctrl swaps Path Select and Direct Select while held (GitHub issue 248), the arrow
  // tools' version of the Pen's Ctrl latch; the cursor follows (apply_arrow_cursor).
  void set_arrow_swap(bool active);
  void apply_arrow_cursor();
  // Path transform session hover cursor: Free Transform's resize, move and per-corner
  // rotate cursors for the zone a press would grab (GitHub issue 248).
  void apply_path_transform_cursor(QPoint widget_point, Qt::KeyboardModifiers modifiers);
  mutable std::optional<patchy::VectorPath> text_area_path_cache_;
  mutable std::optional<patchy::LayerId> text_area_path_layer_;
  mutable std::uint64_t text_area_path_revision_{0};
  [[nodiscard]] patchy::Layer* vector_mask_target_layer() const;
  void apply_path_edit(patchy::VectorPath path, const QString& label,
                       const std::vector<int>& touched_groups, const std::map<int, int>& group_copies = {});
  [[nodiscard]] QPointF path_point_to_screen(double x, double y) const;
  [[nodiscard]] std::pair<int, int> path_anchor_at(QPointF widget_point) const;
  [[nodiscard]] int path_handle_at(QPointF widget_point, std::pair<int, int>& anchor) const;
  [[nodiscard]] bool path_segment_at(QPointF widget_point, std::pair<int, int>& segment,
                                     double& segment_t) const;
  // Cross-layer Direct Select: hit tests against an arbitrary path, the
  // eligibility filter for other panel-selected shape layers, and the shared
  // shape-layer write (re-bake + dirty flags + bounded repaint).
  [[nodiscard]] std::pair<int, int> anchor_hit_in(const patchy::VectorPath& path,
                                                  QPointF widget_point) const;
  [[nodiscard]] bool segment_hit_in(const patchy::VectorPath& path, QPointF widget_point,
                                    std::pair<int, int>& segment, double& segment_t) const;
  [[nodiscard]] const patchy::Layer* extra_edit_shape_layer(LayerId id) const;
  void write_shape_layer_path(patchy::Layer& layer, patchy::VectorPath path,
                              const std::vector<int>& touched_groups,
                              const std::map<int, int>& group_copies = {},
                              std::optional<QPointF> whole_path_translation = std::nullopt);
  void arm_path_edit_undo(const QString& label);
  void prune_extra_path_selection();
  bool handle_path_edit_press(QMouseEvent* event, QPointF document_point);
  bool handle_path_edit_move(QMouseEvent* event, QPointF document_point);
  // Applies the anchor/handle drag at document_point under the given modifier
  // state; split out of handle_path_edit_move so Shift press/release mid-drag
  // can replay it at the last raw pointer position.
  bool update_path_edit_drag(QPointF document_point, Qt::KeyboardModifiers modifiers);
  // The total delta a whole-shape drag (Path Select, Ctrl in a shape tool) applies
  // for the pointer travel `raw_total`: Shift's axis constraint, then the Move
  // tool's snapping of the moved shapes' bounds, with the alignment guides it
  // matched stored for the overlay (GitHub issue 695, docs/alignment.md).
  [[nodiscard]] QPointF snapped_shape_drag_total(const VectorPath& path, QPointF raw_total,
                                                 Qt::KeyboardModifiers modifiers);
  // The bounds of each selected shape (a shape group of the target path or of an
  // extra-selected layer) with the drag's applied delta taken back out, and the
  // layers that own them.
  void collect_shape_drag_snap_sources(const VectorPath& path);
  // The snap step of every drag that moves whole shapes (Path Select, Ctrl in a shape
  // tool, a live polygon's center point) and of a drag inside the Free Transform box: the
  // Move tool's scan of `sources` (the moved shapes' bounds at a zero delta) for the travel
  // `total`, a pinned axis keeping its value, with the matches stored for the
  // alignment-guide overlay. Returns the total to apply; `exact_only` returns `total` and
  // stores only exact line-ups; `whole_pixel_total` rounds the landing as for layers.
  [[nodiscard]] QPointF snap_whole_shape_drag(const std::vector<QRectF>& sources,
                                              const std::vector<LayerId>& exclude_ids, QPointF total, bool pinned_x,
                                              bool pinned_y, bool exact_only = false,
                                              bool whole_pixel_total = false);
  // The tight bounds of one shape group's curves, the source rect of that scan.
  [[nodiscard]] static std::optional<QRectF> shape_group_snap_bounds(const VectorPath& path, int shape_group);
  // Applies the drag at the latest pointer position if mouse moves arrived since the
  // last apply (handle_path_edit_move queues one apply per batch of moves).
  void flush_pending_path_edit_drag();
  // Photoshop's vertex constraint: snaps the total drag delta onto the nearest
  // horizontal, vertical, or 45-degree axis (re-evaluated per call, no latch).
  [[nodiscard]] static QPointF constrain_drag_to_axes(QPointF total_delta) noexcept;
  // Shift square constraint for the path-edit marquee (mirrors the selection
  // marquee: side = the smaller drag axis, signs preserved).
  [[nodiscard]] QPointF constrain_marquee_current(QPointF current,
                                                  Qt::KeyboardModifiers modifiers) const;
  void notify_path_selection_changed();
  bool handle_path_edit_release(QMouseEvent* event);
  bool handle_path_edit_key(QKeyEvent* event);
  bool pen_modifies_existing_path(QMouseEvent* event, QPointF document_point);
  // Drops selection keys that no longer index into the path: outside edits
  // (Make Work Path replacing the work path, undo shrinking a subpath) can
  // invalidate them between events; every mutating consumer prunes first.
  void prune_path_edit_selection(const patchy::VectorPath& path);
  void delete_selected_path_anchors();
  [[nodiscard]] QPointF path_transform_map_point(QPointF document_point) const;
  // The box's affine (path_transform_map_point as a QTransform), the original box's
  // corners (TL, TR, BR, BL), the corner quad in document space for some offsets (same
  // order), the box corner under an on-screen corner handle (flips swap them), and the
  // four on-screen corners in TL, TR, BR, BL handle order (GitHub issue 248).
  [[nodiscard]] QTransform path_transform_affine() const;
  [[nodiscard]] std::array<QPointF, 4> path_transform_original_corners() const;
  [[nodiscard]] std::array<QPointF, 4> path_transform_quad(const std::array<QPointF, 4>& offsets) const;
  [[nodiscard]] int path_transform_corner_index(TransformHandle corner) const;
  [[nodiscard]] std::array<QPointF, 4> path_transform_handle_corners() const;
  [[nodiscard]] bool path_transform_distorted() const noexcept;
  [[nodiscard]] patchy::VectorPath path_transform_preview_path() const;
  // The groups a transformed path touches (keyShapeInvalidated drops their live shapes).
  [[nodiscard]] std::vector<int> path_transform_touched_groups(const patchy::VectorPath& transformed) const;
  // Live fill (GitHub issue 248): a shape layer or vector mask target re-rasterizes with
  // the preview path on every change, un-armed; the restore puts the layer back as the
  // session found it, only while it still holds the session's last write.
  void refresh_path_transform_live_fill();
  void restore_path_transform_owner();
  [[nodiscard]] TransformHandle path_transform_handle_at(QPointF widget_point) const;
  bool handle_path_transform_press(QPointF document_point, QPointF widget_point, Qt::KeyboardModifiers modifiers);
  bool handle_path_transform_move(QMouseEvent* event, QPointF document_point);
  bool handle_path_transform_key(QKeyEvent* event);
  void draw_path_transform_overlay(QPainter& painter);
  void draw_path_edit_overlay(QPainter& painter);
  // Display-only mapping for a layer whose pixels are being previewed by a
  // Move drag or a Free Transform session: the path overlay follows the
  // preview instead of sitting at the committed position until release.
  // Hit-testing keeps document coordinates (the session owns the mouse).
  [[nodiscard]] QTransform free_transform_preview_delta() const;
  // The committed layer -> document: transform_session_delta, after the step to the upright
  // drawing when the box holds one.
  [[nodiscard]] QTransform transform_layer_delta() const;
  // The session layer as the box holds it: the document's own, or its upright drawing.
  [[nodiscard]] const Layer* transform_content_layer(const Layer& layer) const noexcept;
  // The document with the box's upright drawing in the session layer's place, for the drag
  // snapshots; nullopt while the box holds the layer itself.
  [[nodiscard]] std::optional<Document> transform_upright_document() const;
  void use_transform_upright_layer(std::shared_ptr<const UprightLayer> upright);
  // The commit's half: has the host draw the layer upright in the document, where the box puts
  // it. `on_top` says whether the box still has to transform the result.
  bool commit_transform_upright_layer(LayerId id, bool box_changed, bool& on_top);
  // The linear part of the session's corner offsets and size, without its rotation and flips.
  [[nodiscard]] QTransform transform_box_slant() const;
  [[nodiscard]] bool transform_is_distorted() const noexcept;
  // The box's affine (free_transform_delta of the session); ignores corner offsets.
  [[nodiscard]] QTransform transform_affine_delta() const;
  // Original box -> document for the whole session: the affine when undistorted,
  // else the homography onto the corner quad.
  [[nodiscard]] QTransform transform_session_delta() const;
  // Source image (covering the original box) -> document, distortion included.
  [[nodiscard]] QTransform transform_session_source_to_document(QSize source_size) const;
  [[nodiscard]] QTransform transform_session_image_to_document(const QImage& image) const;
  [[nodiscard]] std::array<QPointF, 4> transform_original_corners() const;
  // Width and height factors the corner offsets add on top of the box (1, 1 while
  // undistorted): the mean extent of opposite sides along the box's own axes over
  // the original size. The options bar's W and H show box scale times these.
  [[nodiscard]] QPointF transform_distortion_scale_factors() const noexcept;
  [[nodiscard]] std::array<QPointF, 4> transform_quad_for_offsets(const std::array<QPointF, 4>& offsets) const;
  // Original corner index (0 TL, 1 TR, 2 BR, 3 BL) a box handle sits on, flips included.
  [[nodiscard]] int transform_corner_index_for_handle(TransformHandle handle) const noexcept;
  // The two corner handles at the ends of an edge handle, clockwise.
  [[nodiscard]] static std::pair<TransformHandle, TransformHandle> transform_edge_corner_handles(TransformHandle edge);
  [[nodiscard]] static bool transform_handle_is_corner(TransformHandle handle) noexcept;
  [[nodiscard]] static bool transform_handle_is_edge(TransformHandle handle) noexcept;
  [[nodiscard]] QPointF distorted_transform_handle_position(TransformHandle handle) const;
  [[nodiscard]] TransformHandle distorted_transform_handle_at(QPoint widget_point) const;
  // The EdgesAndCorners hit zones (move-tool.md) on a convex quad given in widget space,
  // on-screen corner order TL, TR, BR, BL: the distorted Free Transform box and the
  // Perspective Crop quad share them. `rotate_stem` is the box's rotate handle, nullopt
  // when it has none (the rotate reach outside each corner still reports Rotate).
  [[nodiscard]] static TransformHandle quad_handle_at(const std::array<QPointF, 4>& corners,
                                                      std::optional<QPointF> rotate_stem, QPointF point);
  // A handle's widget position on such a quad (edges at their midpoints; Move at the centroid).
  [[nodiscard]] static QPointF quad_handle_position(const std::array<QPointF, 4>& corners, TransformHandle handle);
  // On-screen outward direction (degrees, y down) of a handle on the distorted quad.
  [[nodiscard]] double distorted_transform_handle_direction(TransformHandle handle) const;
  void draw_distorted_transform_controls(QPainter& painter) const;
  // Cursor for a pointer over the session box (distorted or not).
  // Session hover cursor. `modifiers` (folded from the current event) pick the gesture
  // a press would start, so Ctrl over a handle already shows the distort hint.
  void apply_session_transform_cursor(QPoint widget_point, Qt::KeyboardModifiers modifiers);
  // True when the point lies inside the session's (possibly distorted) box.
  [[nodiscard]] bool transform_session_box_contains(QPoint widget_point) const;
  // The pure Skew/Distort/Perspective pieces (GitHub issue 225), shared with the path
  // transform session (GitHub issue 248): the gesture a handle drag makes under the held
  // modifiers and an Edit > Transform mode; the corner offsets after a drag `delta` (in the
  // original box's frame; corners in the layer's TL, TR, BR, BL order, `edge_corners` the
  // grabbed edge's two corner indices); the convex-quad guard (+1/-1, 0 when concave,
  // self-crossing or collapsed); a handle's on-screen outward direction on a quad given in
  // on-screen TL, TR, BR, BL handle order; and the gesture cursor (false for Scale).
  [[nodiscard]] static TransformDragKind transform_drag_kind_for_mode(TransformHandle handle,
                                                                      Qt::KeyboardModifiers modifiers,
                                                                      TransformDistortMode mode) noexcept;
  [[nodiscard]] static std::array<QPointF, 4> transform_distorted_offsets(
      TransformDragKind kind, int corner, std::pair<int, int> edge_corners, QPointF delta, bool symmetric,
      const std::array<QPointF, 4>& start_offsets, const std::array<QPointF, 4>& original_corners);
  [[nodiscard]] static int transform_quad_winding(const std::array<QPointF, 4>& quad);
  [[nodiscard]] static double transform_quad_handle_direction(const std::array<QPointF, 4>& handle_corners,
                                                              TransformHandle handle);
  bool apply_transform_gesture_cursor(TransformDragKind kind);
  [[nodiscard]] TransformDragKind transform_drag_kind_for(TransformHandle handle,
                                                          Qt::KeyboardModifiers modifiers) const noexcept;
  // Sets up a Skew/Distort/Perspective drag at press; false (with a status message)
  // when the gesture would need a non-affine result the target cannot take.
  bool begin_transform_distort_drag(TransformHandle handle, Qt::KeyboardModifiers modifiers, QPointF document_press);
  // A corner or side drag whose gesture the held modifiers change mid-drag (Ctrl
  // pressed or released, GitHub issue 351) restarts from the press state as the new
  // gesture; true when it switched.
  bool retarget_transform_drag(Qt::KeyboardModifiers modifiers);
  // The passive Move box's cursor over a corner or side: the skew/distort gesture
  // cursor while Ctrl is held (a press there distorts, GitHub issue 351), else the
  // resize cursor. False when the point is not on a corner or side.
  bool apply_move_box_handle_cursor(QPoint widget_point, Qt::KeyboardModifiers modifiers);
  void update_free_transform_distort(QPointF document_point, Qt::KeyboardModifiers modifiers);
  [[nodiscard]] QTransform layer_preview_transform(patchy::LayerId id) const;
  // Document-space bounds of the overlay-drawn layer paths that currently
  // ride a preview transform (mapped through it, padded for anchor squares);
  // empty when nothing is previewing. Unioned into the drag repaint rects.
  [[nodiscard]] QRectF path_overlay_preview_document_rect() const;
  // The first vertex's direction, in radians and in document space, for a Polygon drag from
  // `center` to `radius_point`: toward the pointer, or the nearest 15 degree step while Shift
  // is held (shape_shift_constrained_). The preview, the committed shape and Pixels mode all
  // read it, so they agree.
  [[nodiscard]] double polygon_drag_angle(QPointF center, QPointF radius_point) const;
  [[nodiscard]] patchy::LiveShapeParams polygon_drag_params(QPointF center, QPointF radius_point) const;
  [[nodiscard]] patchy::PathSubpath polygon_drag_subpath(QPointF center, QPointF radius_point) const;
  void commit_polygon_drag(QPointF center, QPointF radius_point);
  void commit_custom_shape_drag(QRectF bounds);
  [[nodiscard]] QRect draw_mask_line(QPoint from, QPoint to, bool erase);
  [[nodiscard]] QRect draw_mask_gradient(QPoint from, QPoint to);
  [[nodiscard]] QRect draw_mask_rectangle(QPoint from, QPoint to, bool erase);
  [[nodiscard]] QRect draw_mask_ellipse(QPoint from, QPoint to, bool erase);
  [[nodiscard]] QRect render_mask_shape(QRect rect, bool erase, patchy::ShapeKind kind);
  [[nodiscard]] QRect flood_fill_mask(QPoint start);
  void begin_color_pick(QPoint widget_position, QPoint global_position);
  void update_color_pick(QPoint widget_position, QPoint global_position);
  void end_color_pick();
  void set_picked_color(QColor color, std::optional<int> alpha, double intensity_stops = 0.0);
  void pick_color(QPoint point);
  void magic_wand_select(QPoint start);
  // Quick Select stroke lifecycle. The drag only accumulates the brush footprint (seed mask +
  // overlay polyline); the segmentation runs ONCE in finish_quick_select_stroke() after the
  // gesture ends. Do not add live per-move classification before Nov 3, 2029: classify-and-
  // display while brush input is being received is claimed by Adobe's US 8050498.
  void begin_quick_select_stroke(QPoint document_point);
  void extend_quick_select_stroke(QPoint document_point);
  void finish_quick_select_stroke();
  void cancel_quick_select_stroke();
  void stamp_quick_select_segment(QPoint from, QPoint to);
  void draw_quick_select_stroke_overlay(QPainter& painter) const;
  // Selection Brush stroke lifecycle (canvas_widget_selection_brush.cpp). The stroke paints
  // round-tip coverage where the pointer goes and nothing else: no image pixel is read, so
  // nothing snaps, grows or segments (docs/legal-constraints-selection.md, "Selection Brush").
  // The release adds the coverage to the selection or subtracts it, as one undo step.
  void begin_selection_brush_stroke(QPoint document_point, Qt::KeyboardModifiers modifiers);
  void extend_selection_brush_stroke(QPoint document_point);
  void finish_selection_brush_stroke();
  void cancel_selection_brush_stroke();
  void stamp_selection_brush_segment(QPoint from, QPoint to);
  void invalidate_selection_brush_tiles(QRect dirty);
  void patch_selection_brush_tiles();
  [[nodiscard]] double selection_brush_overlay_scale() const;
  [[nodiscard]] std::array<QRgb, 256> selection_brush_overlay_colors() const;
  void render_selection_brush_tint(QImage& tile, QPoint tile_origin, QRect area, const std::array<QRgb, 256>& colors,
                                   const PixelBuffer& base, QRect base_rect) const;
  [[nodiscard]] QImage selection_brush_tile(QPoint tile_origin, const std::array<QRgb, 256>& colors) const;
  void draw_selection_brush_overlay(QPainter& painter, const QRectF& target_rect, QRect exposed);
  [[nodiscard]] QCursor selection_brush_cursor(SelectionMode mode) const;
  // The live ants (docs/selection-brush.md, Overlay): a marching-ants tick hands what the stroke
  // painted since the last retrace to a worker, which folds it into the live region and traces
  // it for the view; the paint draws those paths, mapped to the current view, instead of the
  // committed selection's.
  void schedule_selection_brush_live_outline();
  void reset_selection_brush_live_outline();
  [[nodiscard]] std::optional<SelectionOutlineScreenPaths> selection_brush_live_outline_paths() const;
  void trace_selection_outline_in_background(SelectionOutlineScreenPaths bridge);
  [[nodiscard]] const SelectionOutlineScreenPaths* selection_outline_bridge() const;
  // Object Selection gesture (canvas_widget_object_select.cpp, docs/ai-selection.md). The
  // drag only draws a plain rectangle outline; the network solves ONCE on release from ONE
  // prompt (the box, or the click point) and the result combines by plain selection
  // boolean. See the patent boundary in src/ai/segmentation_engine.hpp.
  void begin_object_select(QPoint widget_position, QPoint document_point, Qt::KeyboardModifiers modifiers);
  void extend_object_select(QPoint document_point);
  void finish_object_select(QPoint widget_position);
  void cancel_object_select();
  void draw_object_select_overlay(QPainter& painter) const;
  // The whole-image SAM embedding of the current object-selection source, computed on a
  // tracked worker the first time the tool is pressed and reused for clicks (and boxes too
  // big for zoom-to-box) until the document, the sampled layer, Sample All Layers, or the
  // sampled pixels change. Document change notifications only mark it for verification: the
  // next press hashes the source pixels and re-encodes only when they differ (a
  // selection-only undo keeps the embedding). A box with a zoom-to-box region encodes that
  // region at release instead (solve_object_select).
  void ensure_object_select_embedding();
  void invalidate_object_select_embedding() noexcept;
  // `grow_pixels` goes to apply_automatic_selection_mask; `no_object_message`, when set,
  // replaces the status line for an empty result. A non-empty `must_overlap` also counts a
  // result whose half-coverage pixels miss it as empty (nothing is applied).
  bool solve_object_select(bool is_click, QPoint point, QRect box, SelectionMode operation, QString history_label,
                           int grow_pixels = 0, QString no_object_message = {}, const QRegion& must_overlap = {});
  // Content-Aware Move's Object Selection pass on the outline just drawn (`box`, its
  // bounds): one box prompt, grown and feathered; the outline stays when nothing usable comes back.
  bool content_aware_move_object_pass(QRect box);
  void mark_object_select_embedding_unverified() noexcept;
  // Spot Healing stroke lifecycle (canvas_widget_spot_healing.cpp). The drag
  // only accumulates the soft brush footprint (mask + overlay polyline); the
  // heal is computed ONCE in finish_spot_heal_stroke() after the gesture ends,
  // from one coherent rigid source mapping (core/spot_heal.hpp, footprint
  // shape only) plus the classic healing membrane of the expired US 6587592
  // (core/heal_membrane.hpp). No PatchMatch-style offset propagation or
  // perturbation, reshuffling, or gradient-domain compositing of source
  // gradients may be added here, and a content-driven source search must
  // follow the exhaustive exemplar boundary in docs/legal-constraints-filters.md
  // (US 8285055/8340463/8355592, US 9058699, live-classification US 8050498).
  void begin_spot_heal_stroke(QPoint document_point, std::optional<QPointF> connect_from);
  void extend_spot_heal_stroke(QPoint document_point);
  void finish_spot_heal_stroke();
  // The release-time heal shared by the Spot Healing stroke and Remove Object:
  // `mask` (row-major coverage over `bounds`) is healed from `snapshot`
  // through `source_map` plus the membrane, written to `layer` and reported
  // to the edit target. `clip_to_selection` multiplies in the selection
  // coverage (a stroke); Remove Object's mask IS the selection. Returns the
  // written rect (empty when nothing was written).
  // `edge_band` > 0 fades the solved offsets to none that many pixels inside the region
  // (Content-Aware Move's fill of the old spot; core/heal_membrane.hpp).
  QRect heal_mask_from_surroundings(QRect bounds, const std::vector<std::uint8_t>& mask, const QImage& snapshot,
                                    const SpotHealSourceMap& source_map, Layer& layer, bool clip_to_selection,
                                    int edge_band = 0);
  void cancel_spot_heal_stroke();
  void stamp_spot_heal_segment(QPoint from, QPoint to);
  void draw_spot_heal_stroke_overlay(QPainter& painter) const;
  // Red Eye gesture (canvas_widget_red_eye.cpp): a click corrects around the press point,
  // a drag corrects inside the dragged box; both run once on release.
  void begin_red_eye_gesture(QPoint document_point);
  void update_red_eye_gesture(QPoint document_point);
  void finish_red_eye_gesture(QPoint document_point);
  void cancel_red_eye_gesture();
  [[nodiscard]] QRect red_eye_drag_box() const;
  void draw_red_eye_overlay(QPainter& painter) const;
  // Crop tool session (canvas_widget_crop.cpp). crop_drag_rect is the third
  // deliberately-unmerged twin of marquee_selection_rect/shape_drag_rect.
  [[nodiscard]] QRect crop_drag_rect(QPoint anchor, QPoint current) const;
  [[nodiscard]] TransformHandle crop_handle_at(QPoint widget_point) const;
  void begin_crop_drag_out(QMouseEvent* event, QPoint document_point);
  // What a left press at `widget_point` starts in a Crop session. The press and every hover
  // path ask this one function, so the cursor names the gesture the press makes.
  enum class CropPressGesture { Straighten, DrawBox, Rotate, MoveBox, Resize };
  struct CropPressTarget {
    CropPressGesture gesture{CropPressGesture::DrawBox};
    TransformHandle handle{TransformHandle::None};  // MoveBox and Resize only
  };
  [[nodiscard]] CropPressTarget crop_press_target_at(QPoint widget_point, Qt::KeyboardModifiers modifiers) const;
  // The idle Crop pointer, the one a theme may replace: a press draws a box.
  [[nodiscard]] QCursor crop_draw_cursor() const;
  void apply_crop_hover_cursor(QPoint widget_point, Qt::KeyboardModifiers modifiers);
  void handle_crop_session_press(QMouseEvent* event);
  // A left double-click inside the Crop box or the Perspective Crop corners, off the
  // handles, applies the crop like Enter. False where it is only a second press.
  bool commit_crop_on_double_click(QMouseEvent* event);
  void update_crop_drag_out(QPoint document_point, Qt::KeyboardModifiers modifiers);
  void update_crop_adjust_drag(QPointF widget_point, Qt::KeyboardModifiers modifiers);
  void update_crop_rotate_drag(QPointF widget_point, Qt::KeyboardModifiers modifiers);
  void finish_crop_mouse_release(QMouseEvent* event);
  void nudge_crop_rect(QPoint delta);
  void begin_crop_straighten_line(QMouseEvent* event);
  void finish_crop_straighten_line(QMouseEvent* event);
  void cancel_crop_straighten_line();
  void draw_crop_straighten_line(QPainter& painter) const;
  void notify_crop_session_changed();
  void reset_crop_session_state();
  // Move Image Under Crop Box (GitHub issue 699; docs/crop-tool.md). True while the
  // option is on and the Crop tool has its session: the box keeps its place on screen
  // and the view pans and turns behind it. The zoom is never touched by any of this
  // (docs/legal-constraints.md, "Crop interaction").
  [[nodiscard]] bool crop_view_follows_box() const noexcept;
  // The turn Move Image Under Crop Box adds so the box shows upright: minus its angle, or
  // plus it while the view is flipped (a mirror reverses the box's turn on screen).
  [[nodiscard]] double crop_view_follow_turn() const noexcept;
  [[nodiscard]] QPointF crop_box_center_document() const noexcept;
  // Gives the view the turn the pending box calls for (minus the box's angle while the
  // view follows it, none otherwise) and pans so `anchor_document` sits at
  // `anchor_widget`. False when the pan limits moved the anchor.
  bool sync_crop_view_turn(QPointF anchor_document, QPointF anchor_widget);
  // Sets the box and holds its center at `center_widget`, the view absorbing the
  // box's angle. Refused (nothing changes, false) when the pan limits would move it.
  bool place_crop_box(QRect rect, double angle, QPointF center_widget);
  // Pans so the box's center is the view area's center.
  void center_crop_box_in_view();
  // The option changed under a session: the view takes or gives back the box's angle.
  void apply_crop_move_image_change();
  // The cursor over (or dragging) a box part: a hand inside the box while the image
  // moves under it, the transform cursors otherwise.
  void set_crop_handle_cursor(TransformHandle handle, bool dragging);
  // Frames the canvas, or the active selection's bounds (which override the
  // ratio), when the Crop tool is current and a document is set; a no-op
  // otherwise. Called on tool pick, document swap, and unlock.
  void begin_default_crop_session();
  // A selection set or cleared while the Crop tool still shows its automatic
  // frame (or the box it adopted from the previous selection) re-frames the
  // session so the box follows Select commands and scripts, not only the
  // selection that existed on tool pick. A custom box or an in-flight drag is
  // left alone.
  void follow_selection_into_crop_session();
  // The largest rect of the set ratio inside `within`, centered; `within`
  // itself when no ratio is set.
  [[nodiscard]] QRect ratio_fitted_crop_rect(QRect within) const;
  [[nodiscard]] QRect canvas_document_rect() const noexcept;
  void draw_crop_overlay(QPainter& painter) const;
  // Perspective Crop gestures (canvas_widget_perspective_crop.cpp).
  // What a press grabs on the finished quad: a corner 0-3 (output order), the inside,
  // an edge (Edge + 0 top, 1 right, 2 bottom, 3 left, in output terms) or the rotate
  // reach outside a corner; Free Transform's quad_handle_at zones.
  static constexpr int kPerspectiveCropPartNone = -1;
  static constexpr int kPerspectiveCropPartMove = 4;
  static constexpr int kPerspectiveCropPartEdge = 5;
  static constexpr int kPerspectiveCropPartRotate = 9;
  [[nodiscard]] std::array<QPointF, 4> perspective_crop_widget_quad() const;
  [[nodiscard]] int perspective_crop_part_at(QPoint widget_point) const;
  void handle_perspective_crop_press(QMouseEvent* event);
  void update_perspective_crop_drag(QPointF document_point, Qt::KeyboardModifiers modifiers);
  void finish_perspective_crop_mouse_release(QMouseEvent* event);
  void update_perspective_crop_cursor(QPoint widget_point);
  void draw_perspective_crop_overlay(QPainter& painter) const;
  void draw_perspective_crop_up_marker(QPainter& painter, const QPolygonF& quad) const;
  // Gradient Fill handles (canvas_widget_gradient_handles.cpp, GitHub issue 663).
  // The one gate for where the handles work: the Gradient tool, or another tool while the
  // Shape Appearance window asks for them (set_gradient_handles_forced).
  [[nodiscard]] bool gradient_handles_enabled() const noexcept;
  [[nodiscard]] bool gradient_handles_under_other_tool() const noexcept;
  // Delete or Backspace on a selected stop, Esc during a drag.
  bool handle_gradient_handle_key(QKeyEvent* event);
  // The gradient of `layer` the handles edit now, if any.
  [[nodiscard]] std::optional<GradientHandleTarget> gradient_handle_target(const Layer& layer) const;
  // That gradient, for a layer gradient_fill_handle_layer returned.
  [[nodiscard]] const LayerStyleGradient& gradient_handle_gradient(const Layer& layer) const;
  [[nodiscard]] const Layer* gradient_fill_handle_layer() const;
  [[nodiscard]] Rect gradient_fill_handle_bounds(const Layer& layer) const;
  bool press_gradient_fill_handle(QMouseEvent* event);
  bool move_gradient_fill_handle(QMouseEvent* event);
  bool release_gradient_fill_handle(QMouseEvent* event);
  bool double_click_gradient_fill_handle(QMouseEvent* event);
  bool show_gradient_fill_handle_tooltip(QEvent* event);
  void update_gradient_fill_handle_drag(QPointF widget_point, Qt::KeyboardModifiers modifiers);
  void cancel_gradient_fill_handle_drag();
  void abandon_gradient_fill_handle_drag();
  void set_gradient_fill_handle_hover(GradientHandlePart part);
  void apply_gradient_handle_cursor(GradientHandleCursor kind);
  [[nodiscard]] QCursor gradient_handle_qcursor(GradientHandleCursor kind) const;
  [[nodiscard]] static GradientHandleCursor gradient_handle_cursor_for(GradientHandlePart part);
  bool delete_selected_gradient_stop();
  void set_gradient_opacity_popup_value(int percent);
  void finish_gradient_opacity_popup(bool commit);
  bool show_gradient_stop_context_menu(QPoint widget_point, QPoint global_position);
  void send_gradient_fill_preview();
  void draw_gradient_fill_handles(QPainter& painter) const;
  // Whether paint draws the view preview's patches over the composite; drops a held one
  // once the render has settled.
  [[nodiscard]] bool gradient_fill_view_preview_drawn();
  // A document change the preview did not make itself ends it.
  void note_document_changed_for_gradient_view_preview() noexcept;
  // show_document_preview's worker, its result and the drawing (canvas_widget_document_preview.cpp).
  struct DocumentPreview {
    std::shared_ptr<const Document> document;
    // Full-resolution document rects; from `level` 1 up the images are that display mip.
    std::vector<RenderedDocumentPatch> patches;
    int level{0};
  };
  void start_document_preview_render();
  void install_document_preview(DocumentPreview preview);
  void draw_document_preview(QPainter& painter, const QRectF& target_rect, QRect exposed_rect,
                             const std::function<void(const RenderedDocumentPatch&)>& draw_patch);
  // The part of a patch that is drawn: all of it but its edge pixels.
  [[nodiscard]] QRect document_preview_drawn_rect(const RenderedDocumentPatch& patch) const;
  void note_document_changed_for_document_preview();
  // Whether paint draws the preview's patches; drops a released one once the render settled.
  [[nodiscard]] bool document_preview_drawn();
  // What the view preview's raster is: an edited fill (a handle drag: 1 Mpx and up), a fill
  // being redrawn by a Fill Layer mode drag (any size), the Pixels mode gradient painted
  // over the active pixel layer, or the gradient blended into the active layer's mask
  // (GitHub #762: the composite takes the mask, the layer's content stays as it is).
  enum class GradientViewPreviewKind { FillEdit, FillDrag, PixelsDrag, MaskDrag };
  // `from` and `to` are the drag's document points, read by MaskDrag alone (the other kinds
  // carry the drag in `gradient`).
  bool show_gradient_view_preview(LayerId layer_id, const LayerStyleGradient& gradient, Rect gradient_bounds,
                                  GradientViewPreviewKind kind, QPoint from = {}, QPoint to = {});
  // Turns the preview raster (the gradient alone) into the layer as Pixels mode leaves it.
  void paint_gradient_view_preview_over_layer(const Layer& scaled_layer, QRect raster_rect, std::int32_t step);
  // MaskDrag: gives the preview source's copy of the layer the mask from before the drag,
  // grown to what the release may write; false when the mask cannot be previewed.
  bool prepare_gradient_view_preview_mask(LayerId layer_id, int level);
  // MaskDrag: writes what the release leaves in the mask (draw_mask_gradient) into the
  // preview source's copy of the layer, for the source pixels of `rect`.
  void paint_gradient_view_preview_mask(LayerId layer_id, QRect rect, std::int32_t step, QPoint from, QPoint to);
  // What the Gradient tool's drag leaves in a layer mask, as draw_mask_gradient computes
  // it, for a preview at `step` document pixels per sample:
  // `before` holds the target's samples over `before_rect`, and the result for `rect` is
  // written to `after` (the same layout). `selection`, when set, is the selection's coverage
  // over `rect`.
  void blend_gradient_drag_into_mask(const std::uint8_t* before, std::uint8_t* after, std::size_t stride,
                                     QRect before_rect, QRect rect, std::int32_t step, QPoint from, QPoint to,
                                     const std::uint8_t* selection) const;
  // The selection's coverage for the preview's source pixels of `rect`, sampled once per drag.
  [[nodiscard]] const std::uint8_t* gradient_view_preview_selection(QRect rect, std::int32_t step);
  // What the mask's overlay view shows for the previewed mask over `rect` (source pixels); null
  // for a disabled mask, which the view leaves out.
  [[nodiscard]] QImage gradient_view_preview_mask_overlay(LayerId layer_id, QRect rect) const;
  // The Gradient tool's drag from `from` to `to` as a view preview; false when the layer or
  // the view cannot take it (the painted overlay shows the drag then).
  bool show_gradient_drag_view_preview(QPoint from, QPoint to);
  // Once per paint: renders the drag's preview for the newest pointer position, and drops it
  // when the drag has ended without a commit.
  void refresh_gradient_drag_view_preview();
  // The Pixels mode release, around the paint into the layer: the preview for the final
  // points, then held until the composite with the painted layer is on screen.
  void hold_gradient_drag_view_preview();
  // Puts the pending commit's picture back after a drag that started on top of it ended
  // without a commit of its own; asks the host to finish when the view cannot show it.
  void restore_gradient_fill_pending_preview();
  void flush_gradient_fill_pending_commit();
  // The release of a Fill Layer mode drag (docs/gradients-fill-handles-drag-preview.md, "Release of a new
  // gradient"): begin before the host is told, settle once it has answered. Settling keeps
  // the drag's preview only when the document changed, and ties it to the layer that is
  // active then.
  void begin_gradient_fill_drag_hold(QPoint start, QPoint end);
  void settle_gradient_fill_drag_hold();
  void clear_gradient_fill_drag_hold();
  // Whether paint still draws that preview; drops it once the render has settled.
  [[nodiscard]] bool gradient_fill_drag_hold_drawn();
  void note_document_changed_for_gradient_drag_hold() noexcept;
  // The Gradient tool's drag preview on a layer: the gradient from `a` to `b` (widget
  // points) over the canvas or the active layer, clipped to the selection, and the two end
  // dots.
  void draw_gradient_drag_preview(QPainter& painter, QPoint a, QPoint b, bool fills_canvas, bool end_points);
  // The shape tools' bounding-box handles (canvas_widget_shape_resize.cpp, GitHub issues 690
  // and 716): the Move tool's transform-controls box without its rotate stem, on the active
  // shape layer, on the picked components of a work or saved path in Path mode, or on the
  // pending pixel shape. A press on a handle square resizes, a press just outside a corner
  // rotates; any other press draws.
  [[nodiscard]] const Layer* shape_resize_layer() const;
  // Path mode: the work path or the active saved path whose picked components carry the box.
  [[nodiscard]] std::optional<DocumentPathId> shape_resize_document_path() const;
  // The document bounds of `rect` turned by `angle_degrees` about its center.
  [[nodiscard]] static QRectF turned_rect_bounds(QRectF rect, double angle_degrees);
  [[nodiscard]] TransformHandle shape_resize_handle_at(QPoint widget_point) const;
  bool press_shape_resize_handle(QMouseEvent* event);
  bool move_shape_resize_handle(QMouseEvent* event);
  bool release_shape_resize_handle(QMouseEvent* event);
  void update_shape_resize_drag(QPointF widget_point, Qt::KeyboardModifiers modifiers);
  void cancel_shape_resize_drag();
  void abandon_shape_resize_drag();
  bool apply_shape_resize_cursor(QPoint widget_point);
  // The box is painted in two passes around the path overlay: the dashed frame under the
  // shape's outline (they coincide on a rectangle, and the outline must stay readable),
  // the handle squares over it.
  void draw_shape_resize_frame(QPainter& painter) const;
  void draw_shape_resize_handles(QPainter& painter) const;
  // Repaints where the box was last drawn and where it is now, when they differ: the
  // handle squares reach past the layer bounds a bounded document change repaints.
  void refresh_shape_resize_box();
  // The drag points of a live Polygon or Line (canvas_widget_shape_points.cpp). They share
  // the box's entry points above: press, move, release, cancel, abandon and the cursor.
  enum class ShapePoint { None, First, Second };
  [[nodiscard]] std::optional<ShapeLivePoints> shape_live_points_of(const Layer& layer) const;
  [[nodiscard]] ShapePoint shape_point_at(QPointF widget_point) const;
  bool press_shape_point(QMouseEvent* event);
  void update_shape_point_drag(QPointF widget_point, Qt::KeyboardModifiers modifiers);
  void release_shape_point(QMouseEvent* event);
  void cancel_shape_point_drag();
  bool apply_shape_point_cursor(QPointF widget_point);
  void set_shape_point_hover(ShapePoint point);
  void draw_shape_points(QPainter& painter) const;
  // A box handle or a drag point is being dragged.
  [[nodiscard]] bool shape_handle_drag_active() const noexcept {
    return shape_resize_drag_.has_value() || shape_point_drag_.has_value();
  }
  // Ruler gestures (canvas_widget_ruler.cpp).
  enum class RulerPart { None, Start, End, Second, Body };
  [[nodiscard]] RulerPart ruler_part_at(QPoint widget_point) const;
  void handle_ruler_press(QMouseEvent* event);
  void update_ruler_drag(QPointF document_point, Qt::KeyboardModifiers modifiers);
  void finish_ruler_drag(QMouseEvent* event);
  void cancel_ruler_drag();
  void update_ruler_cursor(QPoint widget_point);
  void draw_ruler_overlay(QPainter& painter) const;
  void notify_ruler_changed();
  // Artboards (canvas_widget_artboard.cpp): the canvas backdrop of an artboard document
  // (checkerboard only inside artboards), the outlines and name labels, and the Artboard
  // tool's handles, add buttons and drag previews.
  void draw_canvas_backdrop(QPainter& painter, const QRectF& target_rect, QRect exposed_rect) const;
  void draw_artboard_overlay(QPainter& painter) const;
  [[nodiscard]] std::optional<LayerId> selected_artboard_id() const;
  [[nodiscard]] QRectF artboard_label_widget_rect(const Layer& artboard) const;
  // What the rendered frame shows under a label (GitHub issue 260): a bounded grid of
  // samples over the pasteboard, another artboard's paper or its content, never work
  // proportional to the document. `light` picks the dark ink; `mixed` says the label
  // straddles light and dark (a label hanging over a neighbouring board's edge), so the
  // ink gets a halo in the other ink to read on both.
  struct ArtboardLabelBacking {
    bool light{false};
    bool mixed{false};
  };
  [[nodiscard]] ArtboardLabelBacking artboard_label_backing(const std::vector<const Layer*>& artboards,
                                                            const QRectF& label_widget_rect) const;
  // The artboard a Move-tool press at `widget_position` selects (and a drag moves), or
  // none (GitHub issue 259): its name label with any setting, and with Auto-Select or
  // Ctrl held its area where no layer is under the pointer. Hover, press and cursor
  // share it so the outline promises exactly what the click does.
  [[nodiscard]] std::optional<LayerId> move_artboard_target_at(QPoint widget_position,
                                                               Qt::KeyboardModifiers modifiers) const;
  [[nodiscard]] QRectF artboard_add_button_widget_rect(QRect artboard_rect, int side) const;
  [[nodiscard]] int artboard_add_button_at(QPoint widget_point) const;
  [[nodiscard]] TransformHandle artboard_handle_at(QPoint widget_point) const;
  [[nodiscard]] QRect artboard_create_rect(QPoint anchor, QPoint current, Qt::KeyboardModifiers modifiers) const;
  [[nodiscard]] QRect artboard_resize_rect(QPoint point, Qt::KeyboardModifiers modifiers) const;
  bool handle_artboard_press(QMouseEvent* event);
  void update_artboard_drag(QMouseEvent* event);
  // The moving artboard's pixels and the canvas without it, once per move.
  void capture_artboard_drag_ghost();
  void finish_artboard_drag(QMouseEvent* event);
  void cancel_artboard_drag();
  bool handle_artboard_label_press(QMouseEvent* event);
  bool handle_artboard_label_double_click(QMouseEvent* event);
  bool handle_move_tool_artboard_press(QMouseEvent* event);
  void begin_artboard_move_drag(const Layer& artboard, QMouseEvent* event);
  bool nudge_selected_artboard(QPoint delta);
  void request_artboard_edit(const ArtboardEditRequest& request);
  void update_artboard_tool_cursor(QPoint widget_point);
  // Patch tool drag lifecycle (canvas_widget_patch_tool.cpp). The drag shows
  // only a raw translated copy of the frozen snapshot; the heal is computed
  // ONCE in commit_patch_tool_drag() on release, with the user-dragged offset
  // as the only source choice, through the classic healing membrane of the
  // expired US 6587592 (core/heal_membrane.hpp). No PatchMatch-style offset
  // propagation or perturbation, reshuffling, gradient-domain compositing of
  // source gradients, or live per-move classification may be added here, and
  // a content-driven source search must follow the exhaustive exemplar
  // boundary in docs/legal-constraints-filters.md (US 8285055/8340463/8355592,
  // US 9058699, live-classification US 8050498).
  [[nodiscard]] bool begin_patch_tool_drag(QPoint document_point);
  void update_patch_tool_drag(QPoint document_point);
  void release_patch_tool_drag(QPoint document_point);
  void cancel_patch_tool_drag();
  void commit_patch_tool_drag();
  // Content-Aware Move's release (docs/content-aware-move.md): Move fills the old spot
  // with the shape-derived map (spot_heal_source_map, the drop region excluded) and then
  // heals the copy in at the drop point; Extend only heals the copy in. Never shows or
  // writes anything in the old spot during the drag (US 9575641 / US 10332291).
  void commit_content_aware_move(QPoint delta, QRect bounds, const std::vector<std::uint8_t>& mask,
                                 std::int64_t mask_area, const QImage& snapshot);
  // Destination New Layer: moves every pixel of `source_id` that differs from
  // `before_pixels` at `before_bounds` onto a new layer above it, restores the source,
  // and selects the new layer.
  void split_content_aware_move_to_new_layer(LayerId source_id, const PixelBuffer& before_pixels, Rect before_bounds);
  // The membrane heal shared by Patch and Content-Aware Move: the region `mask` over
  // `bounds`, written at `bounds` + `destination_offset` with texture read from
  // `source_snapshot` at `source_offset` and the boundary tone from `tone_snapshot`.
  // The caller holds begin_edit and a processing operation.
  // `edge_band` > 0 (Content-Aware Move) fades the solved tone offsets from the selection
  // edge to none that many pixels inside it, so the moved object keeps its colours; 0 is
  // the Patch tool's full membrane.
  void write_patch_heal(Layer& layer, QRect bounds, const std::vector<std::uint8_t>& mask,
                        std::int64_t mask_area, QPoint destination_offset, QPoint source_offset,
                        const QImage& source_snapshot, const QImage& tone_snapshot, bool transparent,
                        int edge_band = 0);
  // Content-Aware Move's fill of the old spot: the copy fill of
  // core/multiscale_inpaint.hpp on a copy of `snapshot` (the drop region excluded from the
  // sources), then its tone match. Runs on a worker under the progress overlay; a null
  // image when no clean source patch is in reach.
  struct ContentAwareMoveHoleFill {
    bool block{false};  // heal the hole in from `offset` (the whole-hole block match)
    QPoint offset;
    QImage filled;  // otherwise the copy fill (null: neither found a clean source)
  };
  [[nodiscard]] ContentAwareMoveHoleFill content_aware_move_hole_fill(QRect hole_bounds,
                                                                      const std::vector<std::uint8_t>& hole_mask,
                                                                      const QImage& snapshot, QRect drop_bounds,
                                                                      const std::vector<std::uint8_t>& drop_mask);
  // The selection follows a dropped copy, as its own history step after the pixel step.
  void move_selection_with_patch_drop(QPoint delta, const QString& history_label);
  void draw_patch_tool_drag_preview(QPainter& painter) const;
  void draw_patch_tool_drag_outline(QPainter& painter) const;
  [[nodiscard]] QCursor quick_select_cursor(SelectionMode mode) const;
  [[nodiscard]] QRegion marquee_selection_region(QPoint anchor, QPoint current) const;
  [[nodiscard]] QRect marquee_selection_rect(QPoint anchor, QPoint current) const;
  // Corner radius the rectangular marquee actually draws with: the user radius
  // clamped to half of `rect`, 0 for other tools or a zero setting.
  [[nodiscard]] double marquee_effective_corner_radius(QRect rect) const noexcept;
  [[nodiscard]] QImage marquee_selection_mask(QPoint anchor, QPoint current, QRect& bounds) const;
  // The live tool state (tool, Radius, Feather, Anti-alias) packed around `rect`.
  [[nodiscard]] MarqueeShape current_marquee_shape(QRect rect) const;
  // Rasterizers shared by the drag-out and the resize handles; they read only
  // the shape, never the live options, so a resize redraws what was drawn.
  [[nodiscard]] QRegion marquee_shape_region(const MarqueeShape& shape) const;
  [[nodiscard]] QImage marquee_shape_mask(const MarqueeShape& shape, QRect& bounds) const;
  // Replaces the selection with `shape` and remembers it as resizable.
  void apply_marquee_shape(const MarqueeShape& shape);
  // The remembered marquee rect while a marquee tool can resize it (not in
  // Quick Mask, no gesture in flight); nullopt hides the handles.
  [[nodiscard]] std::optional<QRect> resizable_marquee_rect() const;
  [[nodiscard]] TransformHandle marquee_resize_handle_at(QPoint widget_point) const;
  void update_marquee_resize_drag(QPoint document_point, Qt::KeyboardModifiers modifiers);
  void apply_marquee_resize_rect(QRect rect);
  // True while a gesture rewrites selection_ on every pointer move (a Replace
  // marquee drag-out or a handle resize); Add/Subtract/Intersect drag-outs keep
  // the existing selection until release, so it stays a snap target for them.
  [[nodiscard]] bool selection_is_live_gesture_output() const noexcept {
    return (selecting_ && selection_operation_ == SelectionMode::Replace) ||
           marquee_resize_handle_ != TransformHandle::None;
  }
  void draw_marquee_resize_handles(QPainter& painter) const;
  [[nodiscard]] QImage lasso_selection_mask(const QPolygon& polygon, QRect& bounds) const;
  [[nodiscard]] QImage lasso_selection_mask(const QPolygonF& polygon, QRect& bounds) const;
  // The one lasso commit (freehand, polygonal and magnetic): with Feather or Anti-alias the
  // outline rasterizes through lasso_selection_mask (mask_outline, which the Magnetic Lasso
  // smooths first), otherwise through a hard winding-fill QRegion clipped to the canvas, and
  // the result combines under selection_operation_. The caller owns the before-edit snapshot.
  void combine_selection_from_lasso(const QPolygon& outline);
  void combine_selection_from_lasso(const QPolygon& outline, const QPolygonF& mask_outline);
  // Polygonal Lasso session (docs/lasso-tools.md). Clicks place vertices with the button
  // up between them and a rubber band follows the pointer; the region is built once, in
  // finish_polygon_lasso(). Shift keeps a segment at 45 degree steps, an Alt drag adds a
  // freehand run. from_lasso marks the Lasso's Alt-release switch, which closes on Alt up.
  // outline: the start click, or a freehand Lasso drag's points for the Alt-release switch.
  // The caller latches selection_operation_ first.
  void start_polygon_lasso(QPolygon outline, bool from_lasso);
  [[nodiscard]] QPoint polygon_lasso_target(QPoint document_point, Qt::KeyboardModifiers modifiers) const;
  void update_polygon_lasso_rubber_band(QPoint document_point, Qt::KeyboardModifiers modifiers);
  void add_polygon_lasso_vertex(QPoint document_point);
  void pop_polygon_lasso_vertex();  // Backspace/Delete: back to the previous vertex
  [[nodiscard]] bool polygon_lasso_start_hit(QPoint widget_point) const;
  void finish_polygon_lasso();
  // Magnetic Lasso trace lifecycle. The hover trace only maintains a snapped path polyline
  // (committed segments + the live segment to the cursor); the selection region is built once
  // in finish_magnetic_lasso().
  void start_magnetic_lasso(QPoint document_point, Qt::KeyboardModifiers modifiers);
  [[nodiscard]] QPoint magnetic_snap(QPoint document_point) const;
  // Shortest path from the current anchor to the point, no cooling. snap_target
  // is false for manual anchor clicks: a manual fastening point is the user's
  // correction tool and must land exactly where clicked (Photoshop semantics).
  void extract_magnetic_live_path(QPoint document_point, bool snap_target = true);
  void cool_magnetic_live_path();                          // auto-drop anchors along a long live path
  void add_magnetic_anchor();                              // manual anchor at the live path end
  void pop_magnetic_anchor();                              // Backspace: drop the newest anchor
  // Close the polygon and commit. The closing segment back to the start snaps
  // to edges like the rest of the trace (Photoshop parity); Alt-closes pass
  // false for the straight segment instead.
  void finish_magnetic_lasso(bool magnetic_close = true);
  [[nodiscard]] int magnetic_anchor_spacing() const noexcept;  // SCREEN px between auto anchors
  void set_selection_from_region(QRegion selection);
  void set_selection_from_mask(QRegion selection, QRect mask_bounds, QImage mask_alpha);
  // Snapshot / drop the pre-gesture selection (region, display region, mask,
  // marquee shape) that restore_selection_before_edit and the history entry use.
  void capture_selection_before_edit();
  void clear_selection_before_edit();
  void restore_selection_before_edit();
  void finish_quick_mask_edit();
  void invalidate_quick_mask_display() noexcept;
  // Marks the cached marching-ants outline stale. Must be called by any code
  // that writes selection_ / selection_display_region_ directly instead of
  // going through the setters above.
  void invalidate_selection_outline() noexcept;
  // Moves the cached marching-ants loops by `step` document pixels instead of
  // retracing them, for a selection translated as a whole (GitHub issue 603).
  void shift_selection_outline(QPoint step) noexcept;
  // The rasterized-selection lookup behind selection_alpha_at (see
  // selection_lookup_bits_): drops it, builds it, and answers one query.
  void invalidate_selection_lookup() noexcept;
  void build_selection_lookup() const;
  [[nodiscard]] bool selection_lookup_contains(QPoint point) const noexcept;
  // Lazily retraces the outline loops after a selection change and refreshes
  // the cached device-space path when zoom/pan/viewport differ from the key it
  // was built for; animation ticks then only restroke the cached path.
  void ensure_selection_outline_screen_path() const;
  // Push an undo entry for a selection change whose pre-edit state is `before`,
  // unless the selection is unchanged.
  void record_selection_history(QString label, const SelectionSnapshot& before, bool coalesce = false);
  [[nodiscard]] SelectionSnapshot selection_snapshot_before_edit() const;
  void notify_selection_mode_changed();
  void update_selection_square_constraint(Qt::KeyboardModifiers modifiers);
  void update_marquee_from_center(Qt::KeyboardModifiers modifiers);
  void refresh_active_marquee_selection();
  [[nodiscard]] bool can_move_selection_at(QPoint document_point, Qt::KeyboardModifiers modifiers) const;
  // Patch and Content-Aware Move: a press here drags the selected region.
  [[nodiscard]] bool patch_press_drags_at(QPoint document_point, Qt::KeyboardModifiers modifiers) const;
  // The edit target refuses every press of `tool` with a status message: Quick Mask and a
  // Smart Filter mask (before a ruler guide is looked at), and a document channel view.
  [[nodiscard]] bool mask_target_refuses_tool(CanvasTool tool) const noexcept;
  [[nodiscard]] bool channel_view_refuses_tool(CanvasTool tool) const noexcept;
  void apply_selection_move(QPoint delta);
  // The per-move half of a selection drag (GitHub issue 603): translates the
  // press-time selection without rescanning its mask or retracing its outline.
  // Release still runs apply_selection_move for the exact result.
  void preview_selection_move(QPoint delta);
  void nudge_selection(QPoint delta);
  [[nodiscard]] SelectionMode selection_operation(Qt::KeyboardModifiers modifiers) const noexcept;
  [[nodiscard]] QRegion combine_selection(const QRegion& candidate) const;
  void combine_selection_from_region(const QRegion& candidate);
  // Derives the candidate region from the mask itself. Use this overload when
  // the region would come from the same QImage being passed: computing it as a
  // sibling argument of std::move(mask) reads the image after the move has
  // already emptied it (argument evaluation order is unspecified; MSVC goes
  // right-to-left), which silently produced an empty selection.
  void combine_selection_from_mask(QRect candidate_bounds, QImage candidate_alpha);
  // The row spans and the partial-alpha test of a selection mask, through the fast scanners
  // of selection_mask_ops or their reference twins (set_selection_fast_paths_for_testing).
  [[nodiscard]] QRegion selection_region_from_mask(const QImage& mask, QRect bounds,
                                                   std::uint8_t minimum_alpha = 1U) const;
  [[nodiscard]] bool selection_mask_has_partial_alpha(const QImage& mask) const;
  void combine_selection_from_mask(QRegion candidate, QRect candidate_bounds, QImage candidate_alpha);
  // `mask_ids`, when asked for, receives the layers whose masks travel with the result
  // (collect_moving_mask_ids).
  [[nodiscard]] std::vector<LayerId> movable_layer_ids(std::vector<LayerId>* mask_ids = nullptr) const;
  // Appends the movable leaves under `root` (position locks inherited from
  // `ancestor_flags`, no duplicates) to `ids`: the shared walk behind
  // movable_layer_ids and alignment_units.
  void collect_movable_leaf_ids(const Layer& root, LayerLockFlags ancestor_flags, std::vector<LayerId>& ids) const;
  // Appends what a move of the folder `root` carries besides those leaves: the folder
  // itself, the folders in it and the adjustment or empty layers in it, each only with a
  // linked mask and no position lock. Nothing for a `root` that is not a folder: moving a
  // child leaves its folder's mask alone.
  void collect_moving_mask_ids(const Layer& root, std::vector<LayerId>& mask_ids) const;
  // The Move state of those masks at rest.
  [[nodiscard]] std::vector<MovingMask> moving_masks_for(const std::vector<LayerId>& mask_ids,
                                                         const std::vector<LayerId>& moving_ids) const;
  // The document region where still content shows a mask that went from one delta to the
  // other. Empty when everything under the masks moves with them (moving_layers_dirty_region
  // covers that).
  [[nodiscard]] QRegion moving_masks_dirty_region(const std::vector<MovingMask>& masks, QPoint old_delta,
                                                  QPoint new_delta) const;
  // Whether a moving layer slides under a mask that stays: its own unlinked one, or one of
  // a folder around it that is not moving.
  [[nodiscard]] bool moving_layers_pass_still_mask(const std::vector<LayerId>& mask_ids,
                                                   const std::vector<LayerId>& moving_ids) const;
  // `target` is a copy of `real` (level 0) or of its preview-scaled copy.
  static void place_moving_masks(Document& target, const Document& real, const std::vector<MovingMask>& masks,
                                 int level, QPoint delta);
  // The selected roots alignment_units works from: `root_ids` normalized, or
  // the canvas selection (falling back to the active layer) when empty.
  [[nodiscard]] std::vector<LayerId> alignment_root_ids(const std::vector<LayerId>& root_ids) const;
  // Moves each listed layer by its own delta in one history entry: the shared
  // body of arrow-key nudges (move_active_layer_by) and Align/Distribute. Null
  // deltas are skipped; all-null pushes no history. Returns the dirty region
  // (partial when a Smart Filter re-render fails, mirroring the nudge path).
  // A nonzero `edit_run_token` records history through the edit-run callback.
  // `mask_deltas` are the folders and adjustment layers whose masks alone move
  // (collect_moving_mask_ids); they join the same history entry.
  [[nodiscard]] QRegion offset_layers(const std::vector<std::pair<LayerId, QPoint>>& deltas,
                                      const std::vector<std::pair<LayerId, QPoint>>& mask_deltas,
                                      const QString& undo_label, bool record_history = true,
                                      std::uint64_t edit_run_token = 0);
  [[nodiscard]] std::optional<QRect> move_hover_outline_rect_at(QPoint widget_position,
                                                                Qt::KeyboardModifiers modifiers) const;
  void update_move_hover_outline(QPoint widget_position, Qt::KeyboardModifiers modifiers);
  // Whether a plain left press here with the Move tool would drag something (a layer,
  // the selected set, an artboard), mirroring the press handler (GitHub issue 170).
  [[nodiscard]] bool move_press_drags_at(QPoint widget_position, Qt::KeyboardModifiers modifiers) const;
  // GitHub issue 532: a plain Move press inside the pixel selection moves the selected
  // pixels of the Free Transform target layer (a floating session committed on release),
  // with Auto-Select on or off. The layer whose selected pixels would move, or nullptr
  // when the press keeps the layer move (no selection, a multi-layer or non-pixel target,
  // nothing of the layer under the selection).
  [[nodiscard]] const Layer* move_float_target_layer() const;
  [[nodiscard]] bool move_press_floats_selection(QPoint document_point) const;
  bool begin_move_selected_pixels_drag(QPointF document_point, Qt::KeyboardModifiers modifiers);
  // The Move tool's idle cursor: transform-box zones, the four-way move cursor where
  // a press drags, the move pointer (arrow with a move badge) where it selects.
  void apply_move_tool_cursor(QPoint widget_position);
  void clear_move_hover_outline();
  [[nodiscard]] QRect moving_layer_outline_rect(const MovingLayer& moving_layer, QPoint delta) const;
  // The document rect the layer dirties at `delta`: bounds shifted, padded by
  // the layer's own effects and by its styled ancestors' summed padding.
  [[nodiscard]] QRect moving_layer_effect_rect(const Layer& layer, const MovingLayer& moving_layer,
                                               QPoint delta) const;
  [[nodiscard]] std::vector<std::pair<LayerId, Rect>> moving_layer_bounds(QPoint delta) const;
  [[nodiscard]] std::vector<std::pair<LayerId, Rect>> moving_layer_bounds(
      const std::vector<MovingLayer>& moving_layers, QPoint delta) const;
  [[nodiscard]] QRegion moving_layers_dirty_region(QPoint old_delta, QPoint new_delta) const;
  [[nodiscard]] QRegion moving_layers_dirty_region(const std::vector<MovingLayer>& moving_layers,
                                                   QPoint old_delta, QPoint new_delta) const;
  [[nodiscard]] QRect moving_layers_outline_dirty_rect(QPoint old_delta, QPoint new_delta) const;
  [[nodiscard]] bool moving_layers_should_use_outline_preview(QPoint old_delta, QPoint new_delta) const;
  [[nodiscard]] QRegion move_active_layer_by(QPoint delta, std::uint64_t edit_run_token = 0);
  // An arrow-key nudge whose patch would hold the key handler (a large layer, or one with
  // effects) renders it on the Move commit worker instead: the layers have moved, the
  // frame on screen stays until the patch lands, and a further nudge joins the pending
  // job, so a held key keeps landing frames. False when the caller should patch as usual.
  [[nodiscard]] bool defer_nudge_patches(const QRegion& dirty, const std::vector<LayerId>& moved);
  void notify_before_edit(const QString& label, std::uint64_t edit_run_token);
  void end_layer_nudge_hold() noexcept;
  void document_changed_impl(QRegion document_region, bool includes_effect_bounds,
                             DocumentChangeReason reason = DocumentChangeReason::Immediate);
  [[nodiscard]] bool live_preview_change_should_refresh_async(const QRegion& document_region,
                                                              DocumentChangeReason reason) const;
  void active_edit_target_changed_impl(QRegion document_region,
                                       DocumentChangeReason reason = DocumentChangeReason::Immediate);
  void notify_document_changed(DocumentChangeReason reason = DocumentChangeReason::Immediate);
  // Resize cursors follow the box's on-screen rotation (angle in degrees).
  void set_transform_cursor_for_handle(TransformHandle handle, double angle_degrees = 0.0);
  // As above, but a Rotate hit shows the rotate cursor of the corner the pointer
  // is beside (the stem handle keeps the plain rotate cursor).
  void set_transform_cursor_at(QPoint widget_point, TransformHandle handle, QRectF document_rect,
                               double angle_degrees);
  // The corner rotate cursor for a pointer off the box: the nearest corner's, by its
  // on-screen direction. `stem_counts` keeps the plain rotate cursor over the stem handle.
  [[nodiscard]] QCursor transform_rotate_cursor_at(QPoint widget_point, QRectF document_rect,
                                                   double angle_degrees, bool stem_counts) const;
  void update_move_transform_controls_dirty(std::optional<QRectF> old_rect);
  [[nodiscard]] std::optional<QRectF> transform_controls_rect_for_layer(const Layer& layer) const;
  [[nodiscard]] std::optional<QRectF> move_transform_target_rect() const;
  // The Move tool's Show Transform Controls box; move_transform_controls_rect() is the
  // drawn, grabbable one (nothing while View > Extras hides it).
  [[nodiscard]] std::optional<QRectF> move_transform_controls_target_rect() const;
  [[nodiscard]] std::optional<QRectF> move_transform_controls_rect() const;
  void set_move_transform_controls_layer(std::optional<LayerId> layer_id);
  void notify_transform_controls_changed();
  [[nodiscard]] QPointF transform_reference_position(QRectF document_rect, double angle_degrees) const;
  bool prepare_free_transform_source();
  // `whole_layers` takes linked partners even with a pixel selection (the Properties
  // panel's size fields, which never transform only the selected pixels).
  [[nodiscard]] TransformTargetCollection collect_free_transform_targets(bool whole_layers = false) const;
  [[nodiscard]] static QRectF transform_targets_content_union(const std::vector<TransformTarget>& targets);
  bool begin_free_transform_multi(TransformTargetCollection collection);
  bool ensure_transform_multi_snapshot();
  void refresh_transform_multi_preview_cache(bool processing_wait);
  void commit_free_transform_multi();
  // `background` (single-layer sessions): the exact patches render on a worker from a
  // snapshot and land through finish_transform_rest_render; what is on screen (the proxy,
  // the clip-group blit or the banded drag patches) stays up until they do.
  void refresh_transform_composited_preview_cache(bool processing_wait = false, bool background = false);
  // Free Transform on a large document (should_prepare_move_preview_async) keeps two renders
  // off the UI thread: the session base (the document with the layer hidden), requested when
  // the session opens, and the exact patches a handle release shows. Until the base lands
  // the canvas keeps the document as it is with the box over it; until the patches land it
  // keeps the drag's last frame. Any synchronous rebuild or refresh, a new drag and the end
  // of the session drop the pending result (the generations).
  [[nodiscard]] bool transform_background_renders_allowed() const noexcept;
  bool request_transform_base_async();
  void finish_transform_base_async(std::uint64_t generation, QImage base, int level,
                                   std::shared_ptr<std::optional<Document>> scaled, bool scaled_built,
                                   std::shared_ptr<PreviewScaleCache> scale_cache, std::uint64_t scale_cache_epoch);
  void cancel_transform_base_async() noexcept;
  // Blocks (pumping non-input events) until a pending base has landed: the commit hold is
  // composed from it.
  void wait_for_transform_base_async();
  void finish_transform_rest_render(std::uint64_t generation, std::vector<RenderedDocumentPatch> patches,
                                    QRect patches_rect);
  void cancel_transform_rest_render() noexcept;
  // The first picture over a fresh base, cheapest first: at the identity transform the
  // exact patch is the render cache's own pixels; otherwise a background or inline render.
  void show_transform_resting_preview();
  bool transform_identity_patches_from_render_cache();
  [[nodiscard]] const TransformLinkedMaskSource* transform_linked_mask_source(const Layer& layer);
  void refresh_transform_preview_for_drag();
  [[nodiscard]] bool transform_drag_should_use_proxy_preview() const;
  void ensure_transform_proxy_image();
  // The latched drag's picture of a styled layer: the layer alone with its mask and effects,
  // mapped through the session delta like the multi-target snapshot. Built once per session,
  // on a worker where the session's other renders run there; the plain proxy shows until then.
  void request_transform_styled_proxy();
  void finish_transform_styled_proxy(std::uint64_t generation, QImage image, QRect document_rect);
  void drop_transform_styled_proxy() noexcept;
  [[nodiscard]] bool transform_styled_proxy_shown() const noexcept;
  bool ensure_transform_clip_group_image();
  void draw_transform_clip_group_preview(QPainter& painter) const;
  void refresh_free_transform_preview_caches();
  void rebuild_transform_base_cache();
  [[nodiscard]] QRect transform_preview_document_rect() const;
  void update_transform_preview_region(QRect previous_document_rect);
  [[nodiscard]] const QImage& transform_base_display_image_for_zoom();
  [[nodiscard]] TransformHandle transform_handle_at(
      QPoint widget_point, TransformHitZones zones = TransformHitZones::EdgesAndCorners) const;
  // The session's Scale and Rotate modes (GitHub issue 299): Rotate turns every
  // corner and side into a rotate grip, Scale drops the rotate reach outside the box.
  [[nodiscard]] TransformHandle transform_handle_for_session_mode(TransformHandle handle) const noexcept;
  [[nodiscard]] TransformHandle transform_handle_at(QPoint widget_point, QRectF document_rect, double angle_degrees,
                                                    TransformHitZones zones = TransformHitZones::HandlesOnly) const;
  // Document offset that, added to the pointer, keeps the grabbed side exactly
  // where it was at the press (so a grab beside an edge never jumps it).
  [[nodiscard]] QPointF transform_handle_grab_offset(TransformHandle handle, QRectF document_rect,
                                                     double angle_degrees, QPointF document_press) const;
  [[nodiscard]] QPointF transform_handle_position(TransformHandle handle) const;
  [[nodiscard]] QPointF transform_handle_position(TransformHandle handle, QRectF document_rect,
                                                  double angle_degrees) const;
  void update_free_transform_preview(QPointF document_point, Qt::KeyboardModifiers modifiers);
  // The drag inside the box: its bounding rect snaps, every edge and the center.
  void update_free_transform_move(QPointF document_point, Qt::KeyboardModifiers modifiers);
  // The bounding rect of the session box as it is drawn (turned or distorted included).
  [[nodiscard]] QRectF free_transform_box_bounds() const;
  // The selection moves with a session on the selected pixels or on the outline alone, so
  // its position in the document is no snap target for that session's move and resize.
  [[nodiscard]] bool transform_drag_carries_selection() const noexcept {
    return free_transform_drag_shows_guides() && (transform_floating_.has_value() || transform_selection_only_);
  }
  void commit_free_transform();
  void commit_free_transform_with_pending_warp();
  // Committed-transform hold frame: the commit paths compose the session's
  // final preview (base + accurate patches, or the same approximate blit the
  // live preview drew) into one canvas image and keep painting it while the
  // render-cache refresh the commit triggered is still pending. Without it,
  // paint fell back to the stale pre-commit cache and the layer flashed at
  // its OLD geometry until the deferred recomposite landed.
  [[nodiscard]] QImage compose_transform_commit_hold_image() const;
  void arm_transform_commit_hold();
  void disarm_transform_commit_hold_if_settled();
  void clear_transform_commit_hold();
  // Quiet state teardown shared by cancel/commit and the warp mode switch: no
  // cursor/update/notify side effects.
  void reset_free_transform_session_state();
  // Cancels a Free Transform or Warp session whose layer left the document.
  void cancel_transform_sessions_on_removed_layers();
  void clear_pending_warp();
  bool resume_pending_warp_session();
  // Warp Transform internals: the working cage lives in CONTENT space and maps to
  // the document through warp_content_to_document_ (for smart objects the mesh
  // hull -> Trnf homography, for pixel layers the layer-bounds translation).
  bool prepare_warp_source();
  // Builds warp_base_cache_ (the document with the warped layer hidden) at the
  // current zoom's composite level when it is missing.
  void ensure_warp_base_cache();
  // Renders warp_preview_patches_ at view resolution (GitHub #200): the display's
  // composite level, only the on-screen document area (plus half a view per side
  // at rest), drag frames with bilinear samples and 16 px cells, resting frames
  // with the session's interpolation and the commit's 4 px cells.
  void refresh_warp_preview_cache();
  // After a zoom or pan: re-renders the resting preview when the view left the
  // rendered area or changed composite level (deferred to the event loop).
  void schedule_warp_preview_view_refresh();
  void refresh_warp_preview_for_view();
  // The document area on screen, grown by margin_fraction of its size per side and
  // clipped to the canvas (the whole canvas while the widget has no size).
  [[nodiscard]] QRect warp_preview_view_rect(double margin_fraction) const;
  // warp_source_image_ box-halved `level` times (cached per session); a null image
  // when the mip cannot be built.
  [[nodiscard]] const QImage& warp_source_for_level(int level);
  // Drops every per-session warp preview cache (base, its mips, patches, source mips).
  void clear_warp_preview_caches();
  [[nodiscard]] std::array<double, 8> warp_document_quad() const;
  // Whether `candidate` keeps the warp placeable (GitHub issue 299): its control hull
  // stays on the near side of the content->document map's horizon (a perspective
  // stage carried into the cage), and its document quad stays within the canvas grown
  // by twice its larger side (at least 4096 px), unless it is no worse than `current`.
  // A handle drag that fails keeps the last good position.
  [[nodiscard]] bool warp_mesh_placement_is_sane(const WarpMeshGrid& candidate,
                                                 const WarpMeshGrid& current) const;
  // Bakes (mesh, content->document map) into the layer at commit quality and, for
  // smart objects, writes the mesh + hull-quad placement metadata. Shared by the
  // warp commit and the free-transform commit of a pending warp session.
  bool bake_warp_into_layer(Layer& layer, const WarpMeshGrid& mesh,
                            const std::array<double, 9>& content_to_document, double content_width,
                            double content_height, const QImage& source_image, bool smart_object,
                            LayerId layer_id, Rect& new_bounds);
  [[nodiscard]] int warp_handle_at(QPoint widget_point) const;
  void draw_warp_transform(QPainter& painter) const;
  void commit_warp_transform();
  void reset_warp_state();
  // One pending-session state for the step history: the free-transform box (rect,
  // angle, flips) or the warp cage (mesh, style), whichever mode is active.
  struct TransformSessionStep {
    QRectF rect;
    double angle{0.0};
    double scale_x_sign{1.0};
    double scale_y_sign{1.0};
    std::array<QPointF, 4> corner_offsets{};
    std::shared_ptr<const UprightLayer> upright;  // what the box holds (null: the layer itself)
    WarpMeshGrid mesh;
    QString warp_style;
    double warp_style_value{0.0};
  };
  [[nodiscard]] TransformSessionStep current_transform_session_step() const;
  [[nodiscard]] static bool transform_session_steps_equal(const TransformSessionStep& a,
                                                          const TransformSessionStep& b);
  // Pushes `before` when the session state differs from it now. A nudge right after
  // a nudge joins that step, so holding an arrow key is one step.
  void record_transform_session_step(const TransformSessionStep& before, bool nudge = false);
  void restore_transform_session_step(const TransformSessionStep& step);
  void clear_transform_session_steps();
  bool constrain_pan() noexcept;
  // Re-anchors the view after the viewport changed from old_size (GitHub issue 241); true
  // when the pan moved. See docs/view-navigation.md, "Viewport resizes".
  bool keep_view_centered_across_resize(QSize old_size) noexcept;
  void notify_view_changed();
  void sync_scroll_bars();
  void apply_view_clip(QWidget& child) const;
  void reclip_children_to_view() const;
  void handle_scroll_bar_value_changed(Qt::Orientation orientation, int value);
  void report_status_error(const QString& message) const;
  void emit_info_for_widget_position(QPoint widget_position) const;
  [[nodiscard]] PenInputSample pen_input_sample_from_tablet_event(const QTabletEvent& event) const;
  [[nodiscard]] PenButtonAction pen_action_for_button(Qt::MouseButton button) const noexcept;
  [[nodiscard]] bool pen_recently_in_proximity() const;
  // True while a press-drag (stroke, drag, pan, zoom drag) owns the pointer: trackpad
  // scroll and pinch must not move the view under it.
  [[nodiscard]] bool view_gesture_blocked_by_pointer() const noexcept;
  [[nodiscard]] bool tablet_event_should_pan(const PenInputSample& sample, QEvent::Type event_type) const noexcept;
  [[nodiscard]] bool tablet_event_should_zoom(const PenInputSample& sample, QEvent::Type event_type) const noexcept;
  void begin_zoom_drag(QPointF widget_position);
  void update_zoom_drag(QPointF widget_position);
  void end_zoom_drag();
  // Multiplies the zoom by kZoomDragFactorPerPixel^delta about zoom_drag_anchor_widget_.
  void apply_zoom_drag_step(double delta_pixels);
  // One move of a horizontal zoom drag (Scrubby Zoom, the Hand's Ctrl or Alt drag): right
  // zooms in, left out, vertical travel ignored. Travel of kZoomClickSlopPx from the press
  // sets `started` (until then the release is a click) and applies all of it at once, so
  // there is no dead zone; zoom_drag_last_pos_ holds the press point until then.
  void update_zoom_scrub(QPointF widget_position, bool& started);
  // The press position clamped onto the document frame (margin presses zoom
  // toward the nearest document edge).
  [[nodiscard]] QPointF zoom_click_anchor(QPointF widget_position) const;
  // The click direction after Alt inverts the Zoom In / Zoom Out mode.
  [[nodiscard]] bool zoom_tool_zoom_out_active(Qt::KeyboardModifiers modifiers) const noexcept;
  // One Zoom-tool click: a step along the zoom ladder about zoom_click_anchor(widget_position).
  void zoom_click_step(QPointF widget_position, bool zoom_out);
  // The Zoom tool's and the Hand's marquee release: fits the view to the rectangle dragged from
  // zoom_start_ to this widget point, when the drag covers kZoomClickSlopPx and the rectangle
  // spans more than a pixel on one axis (a thin strip clamped to an edge still zooms to fit).
  // False, changing nothing, for a smaller one.
  bool zoom_to_marquee(QPoint release_widget_position);
  // Ctrl (Cmd on macOS) or Alt makes a Hand press zoom instead of pan (GitHub issue 304).
  [[nodiscard]] static bool hand_click_zooms(Qt::KeyboardModifiers modifiers) noexcept;
  // The open hand, the Zoom tool's magnifier while hand_click_zooms (Alt shows the minus), or
  // the Rotate View tool's cursor while Shift would make a drag turn the view.
  // During a Hand drag: the closed hand or the magnifier of the mode it is in.
  void apply_hand_cursor(Qt::KeyboardModifiers modifiers);
  // The Hand's left-button drag (the tool, or Space held over another tool; GitHub issues 304,
  // 865, 875) does what the keys say while it is held: no key pans, Ctrl draws the Zoom tool's
  // marquee and zooms into it at the release (with Scrubby Zoom on it zooms live instead), Alt
  // zooms live, and Shift turns the view as the Rotate View tool's drag does, without its snap.
  // Alt wins over Ctrl, and both over Shift. Cancelled is a turn Escape took back: the drag does
  // nothing more, whatever the keys, and still keeps the button from the tool until it comes up.
  enum class HandDragMode : std::uint8_t { None, Pan, ZoomRect, ZoomScrub, Rotate, Cancelled };
  // The zoom step a Hand click takes, from the keys at its press.
  enum class HandDragClick : std::uint8_t { None, In, Out };
  [[nodiscard]] HandDragMode hand_drag_mode_for(Qt::KeyboardModifiers modifiers) const noexcept;
  void begin_hand_drag(const QMouseEvent& event);
  // Leaves the current mode and starts `mode` at this widget point: the marquee's corner, the
  // live zoom's anchor, the turn's first direction and the pan's last position are all taken
  // there, so the view never jumps.
  void set_hand_drag_mode(HandDragMode mode, bool alt, QPointF widget_position);
  // Switches the drag to the mode these modifiers ask for, at the pointer's last position.
  // Nothing while Space is up over another tool: the drag then keeps its mode until the button
  // comes up.
  void sync_hand_drag_mode(Qt::KeyboardModifiers modifiers);
  // The left button came up: zooms into a marquee still held, or takes the press's click step
  // when the pointer never travelled kZoomClickSlopPx, then gives the cursor and hover back.
  void finish_hand_drag(const QMouseEvent& event);
  // Ends the drag without zooming: a lost release, another application, a new press.
  void end_hand_drag();
  // A pan stops moving the view; the Hand's drag may go on in another mode.
  void stop_pan_motion();
  // Space held with no button down makes the hover the Hand's (GitHub issue 825): the move
  // keeps the hand cursor, the tool's hover feedback goes, and this returns true. False when
  // the move is the tool's: no Space, a button down, or a lasso trace following the pointer.
  bool space_hand_hover(QMouseEvent* event);
  // The Space key's first press: it slides a drag's rectangle while one is live, else takes the
  // Hand. The same with or without a dialog's edit lock (GitHub issue 847).
  void begin_space_key_hold(Qt::KeyboardModifiers modifiers);
  // The tool's hover highlights and hints (not its cursor), cleared while the Hand has the hover.
  void clear_tool_hover_feedback();
  // Space released: the tool's hover cursor and feedback at the pointer, without a move.
  void restore_tool_hover(Qt::KeyboardModifiers modifiers);
  void begin_brush_adjust_drag(QPoint widget_position, bool from_tablet = false);
  void update_brush_adjust_drag(QPoint widget_position);
  // Mouse motion during the drag: absolute widget positions from mouse events, relative
  // deltas from a pointer lock (GitHub issue 637, docs/wayland-pointer-lock.md).
  void brush_adjust_pointer_moved(QPoint widget_position);
  void brush_adjust_pointer_moved_relative(QPointF delta);
  void end_brush_adjust_drag(bool commit);
  void draw_brush_adjust_overlay(QPainter& painter) const;
  void draw_brush_adjust_readout(QPainter& painter, QPointF center, double radius) const;
  void notify_brush_settings_changed();
  // Returns the active tip pre-scaled for `size` and feathered for `softness` (the brush Soft
  // setting), from the per-tip cache. With no bitmap tip set this is null unless dynamics are
  // active, in which case the Round brush's synthesized disc stamp is returned.
  [[nodiscard]] std::shared_ptr<const patchy::ScaledBrushTip> scaled_brush_tip_for(int size,
                                                                                   int softness) const;
  void apply_brush_tip_to_options(EditOptions& options, int brush_size, int brush_softness) const;
  [[nodiscard]] QImage brush_tip_stamp_image(int size, int softness) const;
  // Sets a cursor tracing the active tip's outline; false when there is no usable tip shape.
  bool apply_brush_tip_cursor();
  // Brushes whose on-screen footprint exceeds the OS-cursor cap draw their outline as a canvas
  // overlay that follows the pointer instead (the cursor becomes a plain crosshair).
  // The size that drives the hover outline/cursor circle for the active tool (the Quick Select
  // brush has its own diameter, separate from the paint brush).
  [[nodiscard]] int active_outline_brush_size() const noexcept;
  [[nodiscard]] int active_outline_brush_softness() const noexcept;
  [[nodiscard]] QSize brush_outline_display_size() const;
  // The outline as it lands on screen: the display size turned by the tip's angle and the
  // view rotation (a bitmap tip's outline is drawn turned), as an axis-aligned box.
  [[nodiscard]] QSize brush_outline_screen_size() const;
  // The tip outline's on-screen angle (its own angle through the view's turn and flip). A
  // centered box or ellipse drawn at this angle matches the flipped one exactly.
  [[nodiscard]] double brush_tip_outline_turn_degrees() const noexcept;
  // True when a bitmap tip outline must be drawn turned or mirrored.
  [[nodiscard]] bool brush_tip_outline_turned() const noexcept;
  // Turns the painter (already translated to the outline's center) the way the view shows
  // the tip: its own angle, mirrored while the view is flipped, then the view's angle.
  void turn_painter_to_brush_tip(QPainter& painter) const;
  [[nodiscard]] bool brush_outline_uses_overlay() const;
  [[nodiscard]] QRect brush_hover_outline_rect() const;
  void track_brush_hover_position(QPoint widget_position);
  void invalidate_brush_hover_outline(const QRect& previous_outline);
  void draw_brush_hover_outline(QPainter& painter) const;
  void track_eyedropper_sample_outline(QPoint widget_position);
  void hide_eyedropper_sample_outline();
  void draw_eyedropper_sample_outline(QPainter& painter) const;
  [[nodiscard]] QRect sample_loupe_viewport() const;
  void refresh_sample_loupe(QPoint widget_position, QPoint document_point);
  void clear_sample_loupe();
  void draw_sample_loupe(QPainter& painter) const;
  bool perform_pen_button_action(PenButtonAction action, const PenInputSample& sample);
  bool dispatch_tablet_as_mouse(QTabletEvent* event, const PenInputSample& sample);
  // defer_coalesced_drag_move for a pen gesture that takes no synthesized mouse move (the pen
  // button's zoom drag).
  bool defer_pen_gesture_move(const PenInputSample& sample);

  Document* document_{nullptr};
  double zoom_{1.0};
  // The widget position of the top-left of the zoomed, rotated document's bounding box
  // (the document origin itself while the view is upright); see CanvasViewTransform.
  QPointF pan_{40.0, 40.0};
  // Clockwise degrees in (-180, 180]; 0 keeps every axis-aligned path.
  double view_rotation_degrees_{0.0};
  // View > Rotate View > Flip Horizontal and Flip Vertical: the document is mirrored before
  // the turn (CanvasViewTransform).
  bool view_flipped_horizontally_{false};
  bool view_flipped_vertically_{false};
  // Open UprightOverlayScope count: while nonzero the view reports angle 0, unmirrored.
  mutable int upright_overlay_depth_{0};
  // Rotate View tool drag, or the Hand's Shift drag (canvas_widget_rotate_view.cpp).
  bool rotating_view_{false};
  bool rotate_view_pointer_valid_{false};
  double rotate_view_start_angle_{0.0};
  double rotate_view_start_pointer_degrees_{0.0};
  QPointF rotate_view_pivot_{};
  // The viewport size pan_ was last placed or re-anchored for; invalid until something
  // places the view. A hidden tab's resize arrives at show time without an old size, so
  // the re-anchor reads this instead.
  QSize view_size_;
  bool wheel_zooms_{true};
  ScrollDevicePreference scroll_device_{kScrollDeviceDefault};
  struct ZoomAnimation {
    bool active{false};
    double start_zoom{1.0};
    double target_zoom{1.0};
    QPointF start_pan;
    QPointF target_pan;
    // The view the last frame set: a difference means something else moved the view.
    double shown_zoom{1.0};
    QPointF shown_pan;
    int duration_ms{0};
    QElapsedTimer clock;
    // Steps shown since the glide (re)started and when the last one was, for the rule
    // that ends a glide whose frames cannot keep up.
    int steps{0};
    qint64 last_step_ms{0};
  };
  ZoomAnimation zoom_animation_;
  QBasicTimer zoom_animation_timer_;
  // The window with an outstanding frame request for a wheel glide or hand drag.
  QPointer<QWindow> navigation_frame_window_;
  bool request_navigation_frame();
#ifdef Q_OS_WASM
  qint64 last_view_paint_ms_{0};
  struct PanDisplayImage {
    QImage pixels;
    qint64 source_key{0};
    QSizeF extent;
    QRect region;
  };
  PanDisplayImage pan_display_image_;
  bool draw_cached_pan_image(QPainter& painter, const QRectF& target, const QImage& source);
#endif
  [[nodiscard]] int zoom_animation_duration_ms() const;
  [[nodiscard]] static ZoomAnimationDriver zoom_animation_driver();
  void schedule_zoom_animation_frame();
  void advance_zoom_animation();
  void apply_zoom_animation_progress(double progress);
  // Set by a press, cleared by the next ScrollBegin: drops leftover flick momentum.
  bool swallow_scroll_momentum_{false};
  bool zoom_scrubby_{false};
  bool zoom_tool_zooms_out_{false};
  QScrollBar* horizontal_scroll_bar_{nullptr};
  QScrollBar* vertical_scroll_bar_{nullptr};
  bool syncing_scroll_bars_{false};
  QImage render_cache_{};
  bool render_cache_dirty_{true};
  struct OutsideCanvasPatch {
    QRectF bounds;
    QImage image;
    bool moving;
  };
  void invalidate_outside_canvas();
  void draw_outside_canvas(QPainter& painter, QRect exposed);
  void request_outside_canvas_refresh();
  static std::vector<OutsideCanvasPatch> build_outside_canvas_patches(const Document& document,
                                                                      const std::vector<LayerId>& moving,
                                                                      const RenderedDocumentPatch& floating);
  bool show_outside_canvas_{false};
  bool outside_canvas_pending_{false};
  bool outside_canvas_mixed_runs_{false};
  qint64 outside_canvas_float_key_{0};
  std::uint64_t outside_canvas_revision_{1};
  std::uint64_t outside_canvas_built_revision_{0};
  std::vector<LayerId> outside_canvas_moving_;
  std::vector<OutsideCanvasPatch> outside_canvas_patches_;
  bool tiling_preview_enabled_{false};
  // Cached scaled tile for the textured-fill ghost path; cleared alongside the display
  // mips (invalidate_display_mip_cache), which run at every render_cache_ content change.
  QPixmap tiling_tile_pixmap_{};
  QSize tiling_tile_pixmap_size_{};
  RenderCacheDiagnostics render_cache_diagnostics_{};
  bool async_render_cache_in_flight_{false};
  bool async_render_cache_pending_{false};
  bool async_render_cache_explicit_hold_{false};
  // Set by document_changed_drag_region: a region past half the canvas still refreshes as a region.
  bool region_refresh_any_area_{false};
  bool async_render_cache_start_queued_{false};
  std::uint64_t async_render_cache_generation_{0};
  // The generation the in-flight refresh snapshotted at. It trails
  // async_render_cache_generation_ once an invalidation outdated that
  // snapshot; only then does a repaint mark the refresh pending.
  std::uint64_t async_render_cache_in_flight_generation_{0};
  // The document whose render is in render_cache_ (a background refresh's
  // snapshot), with the cache key of that frame. Kept only while a preview
  // dialog holds the canvas (edit_locked_): the next preview refresh renders
  // just the region that changed since then over a copy of the frame
  // (GitHub #601 follow-up). Any other write to the cache changes its key.
  std::shared_ptr<const Document> render_cache_snapshot_{};
  qint64 render_cache_snapshot_key_{0};
  // What the Light layers of the frame in render_cache_ read, and the state of the document
  // it came from (light_picture_state; 0 without one).
  std::shared_ptr<const LightPictureSet> frame_light_pictures_{};
  std::uint64_t frame_light_state_{0};
  // The frame still shows pictures of an earlier state: settle_frame_light is due.
  bool frame_light_stale_{false};
  bool frame_light_settle_queued_{false};
  // A caller of notify_document_changed is about to refresh the whole frame itself.
  bool frame_light_covered_{false};
  std::vector<QImage> display_mip_cache_{};
  QSize display_mip_source_size_{};
  QPoint last_mouse_position_{};
  // The pointer's last move was over the rulers or their corner (GitHub issue 472).
  bool ruler_hover_{false};
  // The pointer is over the canvas: a move or an enter arrived and no leave since.
  bool pointer_inside_{false};
  QPoint last_document_position_{};
  QPointF last_document_position_f_{};
  QPointF stroke_constraint_start_{};
  StrokeConstraintAxis stroke_constraint_axis_{StrokeConstraintAxis::None};
  bool edit_locked_{false};
  bool selection_edits_allowed_while_locked_{false};
  std::function<void()> selection_sampling_callback_;
  QPointF brush_smoothing_last_input_position_{};
  QPointF brush_smoothing_last_rendered_position_{};
  bool brush_smoothing_active_{false};
  bool brush_smoothing_had_movement_{false};
  std::optional<BrushStrokeLayerSnapshot> brush_stroke_layer_snapshot_;
  QPoint clone_source_point_{};
  QPoint clone_source_offset_{};
  // True when a Gradient drag goes to a Gradient Fill layer instead of the pixels (Fill
  // Layer mode on a layer's content).
  [[nodiscard]] bool gradient_drag_makes_fill_layer() const;
  QPoint shape_start_{};
  QPoint shape_current_{};
  // Shift held during a shape drag, read from the drag's own events: a square for
  // Rectangle, Ellipse and Custom Shape, and for Polygon the first vertex's direction in
  // 15 degree steps (GitHub #754). Line has no Shift rule.
  bool shape_shift_constrained_{false};
  [[nodiscard]] bool shape_drag_takes_shift() const noexcept {
    return tool_ == CanvasTool::Rectangle || tool_ == CanvasTool::Ellipse || tool_ == CanvasTool::CustomShape ||
           tool_ == CanvasTool::Polygon;
  }
  bool shape_from_center_{false};
  // Shift held at the shape press: set per press, cleared once the release commits.
  bool shape_press_adds_to_shape_{false};
  MarqueeStyle shape_style_{MarqueeStyle::Normal};
  QSize shape_fixed_size_{1024, 768};
  VectorToolMode vector_tool_mode_{VectorToolMode::Shape};
  std::function<void(patchy::LiveShapeKind, QRectF, QPointF, QPointF)> vector_shape_drawn_callback_;
  std::function<void(patchy::VectorPath, bool, VectorPathSource)> vector_path_committed_callback_;
  std::function<void(patchy::LiveShapeParams)> polygon_committed_callback_;
  std::function<void(CanvasTool, QPointF)> shape_create_requested_callback_;
  // Path Select / Direct Select double-click on a shape layer's geometry.
  std::function<void()> shape_appearance_requested_callback_;
  std::function<std::optional<ShapePreviewAppearance>()> shape_preview_appearance_callback_;
  int polygon_sides_{5};
  int polygon_star_inset_{0};
  int polygon_corner_radius_{0};
  int polygon_inner_radius_{0};
  int polygon_left_curve_{0};
  int polygon_right_curve_{0};
  std::shared_ptr<const patchy::VectorPath> custom_shape_path_;
  bool custom_shape_keep_proportions_{false};
  std::vector<patchy::PathAnchor> pen_anchors_;
  bool pen_session_active_{false};
  bool pen_handle_dragging_{false};
  bool pen_handles_broken_{false};
  QPointF pen_hover_document_{};
  // Ctrl held at press latches the gesture onto the path-edit handlers with
  // DirectSelect semantics (press -> release; releasing Ctrl mid-drag keeps it).
  bool pen_temp_direct_select_{false};
  // Shape tools: Ctrl held while idle (cursor and overlay show Path Select), and the
  // gesture a Ctrl press latched onto the path-edit handlers (press -> release).
  bool shape_ctrl_path_select_{false};
  bool shape_temp_path_select_{false};
  // Move tool on a targeted, unlinked vector mask: the gesture drags the whole mask path
  // through the path-edit handlers as Path Select would (press -> release).
  bool move_vector_mask_drag_{false};
  // A vector mask drag, or a point or handle drag on a shape layer, hides the layer's
  // expensive effects until release (their style masks would rebuild over the whole layer
  // per move); see draft_path_drag_effects and restore_path_drag_effects. A Direct Select
  // drag can move points on several shape layers.
  std::vector<LayerId> path_drag_effects_hidden_layers_;
  // A drag step that translates a shape layer's WHOLE path (Path Select dragging every
  // shape on it) moves the layer's existing raster by the rounded total instead of
  // re-rasterizing per mouse move (GitHub #678): `translation` is the path's total
  // offset since the raster was made, `applied` the whole pixels the raster has moved.
  // finish_path_drag_rasters re-rasterizes from the final path at release, so the
  // committed pixels are exactly a fresh bake.
  struct PathDragRasterLag {
    QPointF translation;
    QPoint applied;
  };
  std::map<LayerId, PathDragRasterLag> path_drag_raster_lag_;
  // Set by update_path_edit_drag around the primary target's write when the step
  // translates every anchor of the path by this amount.
  std::optional<QPointF> path_drag_whole_translation_;
  bool pen_auto_add_delete_{true};
  PenHoverAction path_hover_hint_action_{PenHoverAction::Draw};
  PathHoverTarget path_hover_hint_target_{PathHoverTarget::None};
  // Ctrl-drag of an in-progress session anchor: index into pen_anchors_, -1 idle.
  int pen_session_drag_anchor_{-1};
  QPointF pen_session_drag_last_document_{};
  // Path-edit session state (selection keys are (subpath, anchor) indices).
  enum class PathEditDrag { None, Anchors, HandleIn, HandleOut, Marquee };
  std::set<std::pair<int, int>> path_selected_anchors_;
  // Set while a press that picked another shape layer replays on the new target.
  bool path_press_repicked_ = false;
  // Ctrl held over an arrow tool: path_edit_tool() reports the other arrow.
  bool arrow_swap_active_ = false;
  // Whether the point selection was made by Path Select (whole groups): a Direct
  // Select press starts fresh, a Path Select press expands Direct Select's points.
  bool path_selection_by_path_select_ = false;
  // Alt at a handle press: the drag breaks the smooth pair (Direct Select).
  bool path_drag_break_pair_ = false;
  // Alt at a Path Select press: the first drag move duplicates the selected shapes.
  bool path_drag_duplicate_pending_ = false;
  // A Pen session continuing an open subpath of the target from one of its ends: the
  // subpath, the owner it lives in, its anchors at the start, and whether the session
  // runs reversed (continuing from the first anchor).
  struct PenContinuation {
    int subpath{-1};
    std::pair<int, std::uint64_t> owner{0, 0};
    patchy::PathSubpath original;
    bool reversed{false};
  };
  std::optional<PenContinuation> pen_continuation_;
  // The target owner the point selection was made on (path_edit_target_owner_key).
  std::optional<std::pair<int, std::uint64_t>> path_selection_owner_;
  // Selected anchors on OTHER panel-selected shape layers (never the primary
  // target); drags, nudges, deletes, and the count span both structures.
  std::map<LayerId, std::set<std::pair<int, int>>> extra_selected_anchors_;
  PathEditDrag path_drag_mode_{PathEditDrag::None};
  std::pair<int, int> path_drag_anchor_{-1, -1};
  // The point a one-point Direct Select drag snapped onto (GitHub #555; Alt suppresses it).
  std::optional<std::pair<int, int>> path_weld_target_;
  // A plain Direct Select press on a segment: a click (released before the drag distance) adds
  // a point there; a drag drops it and moves the segment (GitHub #555).
  std::optional<PenHoverHit> path_segment_click_;
  QPointF path_segment_click_press_{};
  QPointF path_drag_last_document_{};
  // Anchor-drag Shift constraint: raw press origin, last raw pointer position
  // (replayed on Shift key transitions), and the total delta already applied.
  QPointF path_drag_origin_document_{};
  QPointF path_drag_raw_document_{};
  QPointF path_drag_applied_delta_{};
  // Whole-shape drag snapping (GitHub issue 695): the moved shapes' bounds at the
  // press and the layers left out of the targets, gathered once per drag, and
  // whether the pointer has travelled far enough from the press to snap (a click
  // that wobbles a pixel must not pull the shape onto a nearby line).
  std::vector<QRectF> path_drag_snap_sources_{};
  std::vector<LayerId> path_drag_snap_exclude_ids_{};
  bool path_drag_snap_sources_ready_ = false;
  bool path_drag_snap_armed_ = false;
  // A drag move not applied yet: each apply re-bakes the shape (a gradient fill
  // costs a full re-render) and recomposites its region, and mouse moves can arrive
  // faster than that (Wayland's uncompressed motion), so one queued apply takes the
  // latest position however many moves came in before it (GitHub #314).
  bool path_drag_apply_pending_{false};
  Qt::KeyboardModifiers path_drag_pending_modifiers_{};
  QPointF path_marquee_start_{};
  QPointF path_marquee_current_{};
  // Last raw pointer position of the marquee drag; Shift key toggles replay
  // the square constraint against it without waiting for a mouse move.
  QPointF path_marquee_raw_current_{};
  bool path_edit_undo_armed_{false};
  bool path_edit_changed_{false};
  qint64 path_nudge_last_ms_{0};
  std::optional<DocumentPathId> active_document_path_;
  bool panel_path_targeted_{false};
  std::vector<LayerId> panel_selected_layer_ids_;
  bool target_path_visible_{true};
  std::function<void()> path_display_dismiss_callback_;
  std::function<void()> path_load_selection_callback_;
  std::function<bool()> edit_text_layer_callback_;
  std::function<void()> path_edited_callback_;
  std::function<void()> path_selection_changed_callback_;
  std::function<void(std::optional<DocumentPathId>)> path_retarget_callback_;
  // The saved path targeted last (GitHub #521): it keeps drawing as an outline, and stays
  // pickable, after a shape layer pick takes the target.
  std::optional<DocumentPathId> last_saved_path_target_;
  std::function<void(const std::vector<LayerId>&)> shape_layers_emptied_callback_;
  // Path free-transform session state. The affine maps the original rect onto
  // the (possibly negative-extent, i.e. flipped) current rect, then rotates
  // about the current center.
  bool path_transform_active_{false};
  patchy::VectorPath path_transform_original_;
  std::set<std::pair<int, int>> path_transform_subset_;  // empty = whole path
  QRectF path_transform_original_rect_;
  QRectF path_transform_current_rect_;
  double path_transform_angle_{0.0};  // radians
  TransformHandle path_transform_drag_handle_{TransformHandle::None};
  QRectF path_transform_drag_start_rect_;
  QPointF path_transform_drag_start_document_;
  double path_transform_drag_start_angle_{0.0};
  // Free Transform's corner offsets (original box frame, TL, TR, BR, BL), so Ctrl
  // distort, Ctrl+Shift skew and Ctrl+Alt+Shift perspective work on paths too.
  std::array<QPointF, 4> path_transform_corner_offsets_{};
  std::array<QPointF, 4> path_transform_drag_start_offsets_{};
  TransformDragKind path_transform_drag_kind_{TransformDragKind::Scale};
  QPointF path_transform_drag_grab_offset_;
  // The modifiers the session cursor last showed, for refreshes without an event.
  Qt::KeyboardModifiers path_transform_cursor_modifiers_{};
  // The live-fill target as the session found it (shape layer or vector-mask owner),
  // the document it lives in, and the path the live fill last wrote into it.
  std::optional<patchy::Layer> path_transform_owner_snapshot_;
  patchy::Document* path_transform_owner_document_{nullptr};
  bool path_transform_owner_is_mask_{false};
  std::optional<patchy::VectorPath> path_transform_live_path_;
  QPoint move_start_{};
  QPoint selection_start_{};
  QPoint selection_current_{};
  QPoint selection_press_widget_position_{};
  QPoint selection_move_origin_document_{};
  QPoint selection_move_preview_delta_{};
  bool selection_move_preview_clipped_{false};
  bool selection_shift_at_press_{false};
  bool selection_shift_released_since_press_{false};
  bool selection_alt_at_press_{false};
  bool selection_alt_released_since_press_{false};
  bool selection_square_constrained_{false};
  CanvasTool tool_{CanvasTool::Brush};
  LayerEditTarget layer_edit_target_{LayerEditTarget::Content};
  ChannelId active_document_channel_id_{0};
  MaskDisplayMode mask_display_mode_{MaskDisplayMode::None};
  QImage mask_display_image_;
  LayerId mask_display_image_layer_{0};
  ChannelId mask_display_image_channel_{0};
  std::uint64_t mask_display_image_revision_{0};
  // The composite separated through the working CMYK space for the ink plate views: four
  // inks per pixel (255 = full ink), from the render cache with that cacheKey.
  std::vector<std::uint8_t> plate_inks_;
  qint64 plate_inks_source_key_{0};
  std::shared_ptr<const CmykWorkingSpace> plate_inks_space_;
  ChannelView channel_view_{};
  // Each plate's ink alone on paper per ink level, for views of several plates.
  std::array<std::array<QRgb, 256>, 4> plate_ink_colors_{};
  std::shared_ptr<const CmykWorkingSpace> plate_ink_colors_space_;
  QColor primary_color_{Qt::black};
  PaintIntensity paint_intensity_{};
  QColor secondary_color_{Qt::white};
  // Palette-mode snap cache; rebuilt lazily when the document palette changes
  // (revisions are app-globally unique, so equal revision = identical palette).
  mutable PaletteLut palette_lut_;
  mutable PaletteSnapContext palette_snap_context_{};
  mutable std::uint64_t palette_lut_revision_{std::numeric_limits<std::uint64_t>::max()};
  int brush_size_{12};
  OpacityValue brush_opacity_;
  int brush_flow_{100};
  int brush_softness_{75};
  std::optional<BrushCursorCache> brush_cursor_cache_;
  bool brush_build_up_{false};
  PaintMode brush_paint_mode_{};
  // The mode the current stroke's pixel writer applies, chosen when the stroke
  // compositor is installed (Normal for every tool but Brush).
  PaintMode brush_stroke_paint_mode_{};
  int mixer_wet_{50};
  std::optional<double> script_brush_spacing_;
  std::function<bool(const QRect&)> script_brush_progress_;
  bool script_brush_cancelled_{false};
  int mixer_load_{50};
  int mixer_mix_{50};
  int mixer_flow_{100};
  bool mixer_sample_all_layers_{false};
  // Stroke Smoothing settings (Brush/Mixer/Eraser; see the setters above), the
  // per-stroke stabilizer, and its catch-up timer + on-canvas leash overlay.
  int brush_smoothing_{0};
  bool brush_smoothing_pulled_string_{false};
  bool brush_smoothing_catch_up_{true};
  bool brush_smoothing_catch_up_end_{true};
  bool brush_smoothing_zoom_adjust_{true};
  patchy::StrokeStabilizer stroke_stabilizer_;
  QBasicTimer stabilizer_timer_;
  // A Dodge, Burn, Sponge or Smudge point the segment spacing held back, painted when the
  // pointer pauses this long (paint_toning_tail, GitHub #660), on the next segment or release.
  static constexpr int kToningTailPauseMs = 30;
  std::optional<QPoint> toning_pending_point_;
  QBasicTimer toning_tail_timer_;
  QRect stroke_leash_overlay_rect_{};
  Qt::KeyboardModifiers stroke_connect_preview_modifiers_{};
  QPoint stroke_connect_preview_pointer_{};
  bool stroke_connect_preview_pointer_inside_{false};
  QRect stroke_connect_preview_rect_{};
  // The stationary catch-up cadence: the timer fires every 16 ms and each tick
  // advances the core stabilizer by this fixed dt (no clock reads in core, so
  // strokes stay deterministic; keep the two constants in step).
  static constexpr int kStrokeStabilizerTimerIntervalMs = 16;
  static constexpr double kStrokeStabilizerTickSeconds = 0.016;
  patchy::MixerBrushState mixer_brush_state_{};
  // Merged-document snapshot captured at mixer stroke start while Sample All
  // Layers is on; null when off. See begin_mixer_brush_stroke().
  QImage mixer_composite_snapshot_;
  std::shared_ptr<const patchy::BrushTip> brush_tip_;
  QString brush_tip_id_;
  patchy::BrushShape brush_shape_{patchy::BrushShape::Round};
  patchy::BrushTipMipChain brush_tip_mips_;
  // Most-recently-used scaled stamps keyed by (target size, softness); pressure-driven size
  // changes hit this instead of rescaling the tip on every dab.
  mutable std::vector<std::pair<std::pair<int, int>, std::shared_ptr<const patchy::ScaledBrushTip>>>
      brush_tip_scaled_cache_;
  patchy::BrushTipStrokeState brush_tip_stroke_state_;
  // The pen sample of a held first dab's press: a click stamps with it, not the release's.
  std::optional<PenInputSample> held_first_dab_pen_sample_{};
  patchy::BrushDynamics brush_dynamics_{};
  double brush_base_angle_degrees_{0.0};
  int brush_base_roundness_{100};
  std::optional<quint32> brush_dynamics_test_seed_;
  quint32 stroke_dynamics_seed_{0};
  QPoint brush_hover_widget_position_{};
  bool brush_hover_position_valid_{false};
  mutable QImage brush_outline_overlay_image_;  // cached tip outline at display scale
  mutable QString brush_outline_overlay_key_;
  mutable QRect brush_outline_drawn_rect_{};  // the hover outline as last painted
  GradientMethod gradient_method_{GradientMethod::Linear};
  GradientToolMode gradient_tool_mode_{GradientToolMode::Pixels};
  std::function<void(QPoint, QPoint)> gradient_fill_drawn_callback_;
  bool gradient_reverse_{false};
  int gradient_opacity_{100};
  std::optional<GradientDefinition> gradient_definition_;
  int wand_tolerance_{24};
  bool wand_contiguous_{true};
  bool wand_sample_all_layers_{false};
  int wand_sample_size_{1};
  int quick_select_size_{32};
  bool quick_select_sample_all_layers_{false};
  bool quick_select_enhance_edge_{false};
  int selection_brush_size_{patchy::kDefaultSelectionBrushSize};
  int selection_brush_hardness_{patchy::kDefaultSelectionBrushHardness};
  // The selection tint: Quick Mask's red at 50% by default (tools/selectionBrushOverlayColor).
  QColor selection_brush_overlay_color_{255, 0, 0};  // color-literal-ok: the user's overlay color, not chrome
  int selection_brush_overlay_opacity_{50};
  int selection_brush_opacity_{100};
  bool show_transform_controls_{true};
  bool move_transform_box_awaits_layer_pick_{false};
  ShapePixelStyle shape_pixel_style_;
  int shape_corner_radius_{0};
  int fill_opacity_{100};
  int fill_softness_{0};
  int fill_tolerance_{32};
  bool fill_contiguous_{true};
  bool auto_select_layer_{true};
  MoveAutoSelectTarget auto_select_target_{MoveAutoSelectTarget::Layer};
  SelectionMode selection_mode_{SelectionMode::Replace};
  // Per-tool combine modes; selection_mode_ mirrors the active selection tool's
  // entry. Indexed by selection_tool_index().
  std::array<SelectionMode, kSelectionToolCount> selection_modes_per_tool_{
      SelectionMode::Replace, SelectionMode::Replace, SelectionMode::Replace, SelectionMode::Replace,
      SelectionMode::Replace, SelectionMode::Replace, SelectionMode::Replace, SelectionMode::Replace,
      SelectionMode::Replace, SelectionMode::Replace,
      SelectionMode::Add};  // the Selection Brush has Add and Subtract only
  // Set when a marquee drag begins with Alt held and no existing selection: the
  // press point is the center and the rectangle grows symmetrically.
  bool marquee_from_center_{false};
  MarqueeStyle marquee_style_{MarqueeStyle::Normal};
  QSize marquee_fixed_size_{1024, 768};
  int marquee_corner_radius_{0};
  int selection_feather_radius_{0};
  bool selection_antialias_{true};
  bool panning_{false};
  // Right-button press position; a release without a drag opens the canvas
  // context menu (canvas_widget_move.cpp). The right button never pans.
  std::optional<QPoint> context_press_pos_;
  QPointer<QMenu> canvas_context_menu_;
  QPointer<CanvasBrushPanel> brush_panel_;  // a child of the window, null once it closed
  struct RetiredContextMenu {
    QPointer<QMenu> menu;
    int loop_level{0};  // QThread::loopLevel() when it hid; safe to delete at or below it
  };
  std::vector<RetiredContextMenu> retired_context_menus_;
  bool spacebar_panning_{false};
  bool spacebar_repositioning_drag_rect_{false};
  QPoint spacebar_reposition_last_document_position_{};
  QPoint spacebar_reposition_origin_document_position_{};
  QPoint spacebar_reposition_start_selection_start_{};
  QPoint spacebar_reposition_start_selection_current_{};
  bool painting_{false};
  CoalescedMouseState coalesced_mouse_state_{};
  CoalescedMousePositionsProvider coalesced_mouse_positions_provider_{};
  UncompressedPointerInputScope stroke_input_scope_{};
  QBasicTimer airbrush_timer_;
  bool airbrush_timer_enabled_{true};
  bool brush_adjust_dragging_{false};
  QPoint brush_adjust_origin_widget_{};
  QPoint brush_adjust_current_widget_{};
  bool brush_adjust_from_tablet_{false};
  // The disc follows the pointer instead of staying on the press point: a pen, or a mouse
  // whose pointer can be neither moved back nor locked (Wayland without the protocols).
  bool brush_adjust_pointer_centered_{false};
  // A mouse drag on Wayland locks the pointer on the press point (GitHub issue 637).
  std::unique_ptr<PointerLockSession> brush_adjust_pointer_lock_;
  bool brush_adjust_pointer_locked_{false};
  // The lock ended mid-drag: the next absolute position re-anchors the offset below.
  bool brush_adjust_rebase_pointer_{false};
  // The drag position the size math reads, and what absolute positions add to reach it
  // after a lock ended mid-drag (the pointer did not travel while it was locked).
  QPointF brush_adjust_drag_position_{};
  QPointF brush_adjust_pointer_offset_{};
  int brush_adjust_start_size_{12};
  int brush_adjust_start_softness_{75};
  std::optional<QPointF> last_stroke_end_document_{};
  // The stroke that ended there painted with Alt's opposite tool (Dodge as Burn and so on): a
  // Shift+click joins it only with Alt held again, and a plain one only a plain stroke
  // (GitHub #662; stroke_end_is_alt_swapped).
  bool last_stroke_end_alt_swapped_{false};
  QElapsedTimer opacity_digit_timer_{};
  int opacity_pending_digit_{-1};
  bool opacity_digit_targets_flow_{false};
  bool opacity_digit_targets_layer_{false};
  bool drawing_shape_{false};
  // Esc dropped the drag that drew a gradient, a line or a shape (cancel_shape_drag) and its
  // button is still down: the moves up to the release belong to nobody, and Esc does nothing more.
  bool shape_drag_cancelled_{false};
  bool dragging_text_rect_{false};
  bool dragging_text_entry_selection_{false};
  Qt::KeyboardModifiers type_mask_press_modifiers_{};
  std::optional<TypeMaskOverlay> type_mask_overlay_;
  // The tint over the session's preview layer with its letters cut out, rebuilt only when the
  // layer's pixels or bounds change (never per repaint).
  struct TypeMaskHoleCache {
    LayerId layer{0};
    std::uint64_t pixel_revision{0};
    QRect bounds;
    QRgb tint{0};
    QImage image;
  };
  TypeMaskHoleCache type_mask_hole_cache_;
  bool move_drag_pending_{false};
  // Selection roots an Alt press asked to duplicate once the drag starts
  // (empty: a plain move). Consumed by the first drag frame.
  std::vector<LayerId> move_drag_duplicate_roots_;
  // The edit run the host opened for this drag's duplicate (0: none): the release's move
  // joins its undo step. Reset by begin_move_drag, set once the copies are dragging.
  std::uint64_t move_drag_copy_run_token_{0};
  struct MoveLayerSelectionGesture {
    QPoint press_widget;
    QPointF anchor_document;
    QPointF current_document;
    std::vector<LayerId> selected_ids;
    std::optional<LayerId> active_id;
    std::optional<LayerId> clicked_id;
    std::vector<LayerId> duplicate_roots;
    bool rectangle_allowed{false};
    bool additive{false};
    bool dragging_rectangle{false};
    // Live pre-selection (GitHub issue 171): collected once when the rectangle
    // starts, then only rect tests per pointer move.
    bool candidates_collected{false};
    std::vector<MoveSelectionCandidate> candidates;
    std::unordered_map<LayerId, QRect> target_outlines;  // document rect per target
    std::vector<LayerId> preview_ids;
  };
  std::optional<MoveLayerSelectionGesture> move_layer_selection_gesture_;
  bool moving_layer_{false};
  bool transforming_layer_{false};
  bool dragging_transform_{false};
  // Drag move coalescing (defer_coalesced_drag_move). Wayland delivers every pointer
  // motion uncompressed; applying each one recomposites the drag preview, so a fast
  // pointer queued seconds of moves and the canvas repainted about once a second.
  struct PendingDragMove {
    QPointF position;
    QPointF global_position;
    Qt::MouseButtons buttons;
    Qt::KeyboardModifiers modifiers;
    // The pen sample of a move made from a tablet event, which is replayed as one; none for a
    // mouse move. A pen's recorded moves and a mouse's are never mixed.
    std::optional<PenInputSample> pen{};
  };
  std::optional<PendingDragMove> pending_drag_move_;
  // Applies a recorded move, as the mouse or tablet event it was made from.
  void replay_drag_move(const PendingDragMove& move);
  // A drag that keeps every point (drag_keeps_every_point) drops no position: the positions
  // recorded before pending_drag_move_'s own (earlier moves and, for a stroke, the samples the
  // platform folded into them), applied before that move's own when it is replayed
  // (replay_stroke_positions_, read by replayed_drag_positions and coalesced_stroke_positions).
  std::vector<StrokeInputPoint> pending_stroke_positions_;
  std::optional<std::vector<StrokeInputPoint>> replay_stroke_positions_;
  bool drag_move_pass_active_{false};
  bool replaying_drag_move_{false};
  // Edge scrolling during drags (canvas_widget_edge_scroll.cpp). Canvas: one of the canvas's
  // own drags is tracked, replayed from drag_edge_scroll_move_ (its last applied move).
  // External: a drag another object runs, applied again through its callback.
  enum class DragEdgeScrollOwner { None, Canvas, External };
  DragEdgeScroller drag_edge_scroller_;
  DragEdgeScrollOwner drag_edge_scroll_owner_{DragEdgeScrollOwner::None};
  PendingDragMove drag_edge_scroll_move_;
  QPointF drag_edge_scroll_external_pointer_;
  DragEdgeScrollReach drag_edge_scroll_external_reach_{DragEdgeScrollReach::Band};
  std::function<bool(QPointF)> drag_edge_scroll_external_reapply_;
  DragMoveCoalescing drag_move_coalescing_mode_{DragMoveCoalescing::Default};
  bool color_picking_{false};
  // Set transiently by the Alt key handler so update_tool_cursor() uses the
  // event's authoritative (folded) Alt state instead of the global keyboard
  // state, which may not have refreshed yet when the app-level filter runs.
  std::optional<bool> alt_color_pick_cursor_override_;
  // The folded modifiers of the key or move event being handled (hover_modifiers).
  std::optional<Qt::KeyboardModifiers> hover_modifier_override_;
  // Type-tool Ctrl+drag (begin_text_layer_move): the gesture is live, and Ctrl as the event
  // reported it for the cursor (the four-way cursor shows over a text layer it would move).
  bool text_layer_move_active_{false};
  std::function<void()> text_layer_move_finished_;
  std::optional<bool> text_ctrl_cursor_override_;
  void finish_text_layer_move();
  // Same rationale for the pen cursor's Alt/Ctrl badges: folded modifiers from
  // the key filter, never the (possibly stale) live keyboard state.
  std::optional<Qt::KeyboardModifiers> pen_cursor_modifier_override_;
  bool selecting_{false};
  bool lassoing_{false};
  bool quick_selecting_{false};
  // Brush footprint accumulated during a Quick Select drag: a doc-sized Grayscale8 stamp mask
  // for the release-time solve plus the raw stroke points for the on-canvas overlay.
  QImage quick_select_seed_mask_;
  QRect quick_select_seed_bounds_;
  QPolygonF quick_select_stroke_points_;
  QPoint quick_select_last_document_point_;
  // The coverage plane belongs to one stroke. The display tiles show the combined selection
  // during the gesture and read from the committed selection between strokes.
  bool selection_brushing_{false};
  std::optional<patchy::SelectionBrushStroke> selection_brush_stroke_;
  QPoint selection_brush_last_document_point_;
  // Keyed by a tile's origin in tile space: document pixels times selection_brush_tile_scale_
  // (screen pixels below 100%, document pixels from 100% up).
  QHash<QPoint, QImage> selection_brush_tiles_;
  double selection_brush_tile_scale_{1.0};
  mutable int selection_brush_tile_builds_{0};
  int selection_brush_tile_patches_{0};
  bool committing_selection_brush_{false};
  // Live ants during a stroke: the result's display region as far as folded, the document rect
  // painted since, the stroke the worker's job belongs to, and the traced paths with the
  // document-to-widget map they were built for.
  QRegion selection_brush_live_region_;
  QRect selection_brush_live_pending_;
  std::uint64_t selection_brush_live_generation_{0};
  bool selection_brush_live_in_flight_{false};
  SelectionOutlineScreenPaths selection_brush_live_paths_;
  QTransform selection_brush_live_paths_map_;
  QRect selection_brush_live_paths_viewport_;
  bool selection_brush_live_paths_valid_{false};
  int selection_brush_live_traces_{0};
  // A Selection Brush release traces the committed ants on a worker
  // (trace_selection_outline_in_background): the job is current while selection_outline_tracing_
  // holds and selection_outline_generation_ (bumped by every outline invalidation or shift) is the
  // one it started with; the bridge paths are drawn meanwhile.
  std::uint64_t selection_outline_generation_{0};
  bool selection_outline_tracing_{false};
  SelectionOutlineScreenPaths selection_outline_bridge_paths_;
  QTransform selection_outline_bridge_map_;
  int selection_outline_background_traces_{0};
  bool object_selecting_{false};
  QPoint object_select_press_widget_{};
  QPoint object_select_release_widget_{};
  QPoint object_select_press_{};
  QPoint object_select_current_{};
  bool object_select_sample_all_layers_{true};
  // What was sampled; the pixels themselves are checked by object_select_source_hash_.
  struct ObjectSelectEmbeddingKey {
    bool sample_all_layers{true};
    bool high_quality{false};  // which model (patchy::ai::SamModel) made it
    LayerId layer{0};
    bool operator==(const ObjectSelectEmbeddingKey&) const = default;
  };
  std::optional<ObjectSelectEmbeddingKey> object_select_embedding_key_;
  std::shared_future<std::shared_ptr<const patchy::ai::SamEmbedding>> object_select_embedding_;
  // Stops the whole-image encode when a box release needs its own region encode instead.
  std::shared_ptr<patchy::ai::InferenceCancel> object_select_encode_cancel_;
  std::uint64_t object_select_source_hash_{0};
  QString object_select_source_error_;
  bool object_select_embedding_unverified_{false};
  int object_select_encodes_started_{0};
  // For the "Analyzing image... N%" estimate: the last encode's duration on this machine.
  QElapsedTimer object_select_encode_started_;
  bool object_select_encode_pending_{false};
  qint64 object_select_last_encode_ms_{800};
  // Spot Healing stroke state (canvas_widget_spot_healing.cpp): doc-sized
  // Grayscale8 soft footprint accumulated during the drag, healed once on
  // release from the press-time source snapshot.
  bool spot_healing_stroke_active_{false};
  QImage spot_heal_footprint_;
  QRect spot_heal_footprint_bounds_;
  QPolygonF spot_heal_stroke_points_;
  QPoint spot_heal_last_document_point_;
  QImage spot_heal_source_cache_;
  // Red Eye state (canvas_widget_red_eye.cpp).
  int red_eye_pupil_size_{50};
  int red_eye_darken_amount_{50};
  bool red_eye_dragging_{false};
  QPoint red_eye_press_point_;
  QPoint red_eye_current_point_;
  // Remove Object repeat cycle: the same selection (bounds plus a hash of its
  // coverage) run again advances to the next geometry-only source candidate.
  int remove_object_attempt_{0};
  bool remove_object_has_last_{false};
  QRect remove_object_last_bounds_;
  std::uint64_t remove_object_last_mask_hash_{0};
  std::function<void()> remove_object_requested_callback_;
  // Crop tool session state (canvas_widget_crop.cpp). All rects/points are in
  // document space; crop_rect_ may extend past the canvas (commit expands).
  bool crop_session_active_{false};
  // True while the box is the automatic canvas frame (ratio-fitted or not): a
  // press inside the canvas then lays out a new rect instead of moving the box.
  bool crop_box_is_default_{false};
  // True while the box descends from the selection it adopted on activation
  // (handles and moves keep it): the marching ants hide meanwhile.
  bool crop_box_from_selection_{false};
  bool crop_dragging_out_{false};
  bool crop_rotating_{false};
  TransformHandle crop_drag_handle_{TransformHandle::None};
  QPoint crop_anchor_document_;
  QPoint crop_current_document_;
  QPoint crop_press_widget_point_;
  QRect crop_rect_;
  QRect crop_drag_start_rect_;
  // The box as a click inside it left it: the pointer's jitter between press and release
  // moves the box, and a double-click takes that back (to crop_drag_start_rect_).
  std::optional<QRect> crop_clicked_rect_;
  QPointF crop_drag_start_point_;
  QPointF crop_drag_grab_offset_;
  double crop_angle_{0.0};
  CropOverlayOptions crop_overlay_options_;
  double crop_rotate_start_angle_{0.0};
  double crop_rotate_start_vector_degrees_{0.0};
  // Straighten (GitHub issue 702): the button's state, the line in flight (document
  // pixels, unsnapped) and whether the button or a held Ctrl started it.
  bool crop_straighten_armed_{false};
  bool crop_straightening_{false};
  bool crop_straighten_from_button_{false};
  QPointF crop_straighten_start_;
  QPointF crop_straighten_end_;
  QPoint crop_straighten_press_widget_;
  // Move Image Under Crop Box: the degrees this session has turned the view by (minus
  // the box's angle while the view follows it), and the widget point the box's center
  // holds through a drag.
  double crop_view_turn_degrees_{0.0};
  QPointF crop_hold_center_widget_;
  // The user's view angle: view_rotation_degrees_ without crop_view_turn_degrees_ (the
  // same number while that is 0). view_rotation() reports it, set_view_rotation sets it.
  double view_user_rotation_degrees_{0.0};
  bool crop_square_constrained_{false};
  bool crop_from_center_{false};
  double crop_ratio_w_{0.0};
  double crop_ratio_h_{0.0};
  bool crop_keep_proportions_{false};
  CropOverlay crop_overlay_{CropOverlay::Thirds};
  int crop_overlay_orientation_{0};
  bool crop_overlay_only_while_dragging_{false};
  std::function<void(QRect, double)> crop_commit_requested_callback_;
  std::function<void()> crop_session_changed_callback_;
  // Perspective Crop session state, document space. Points are the placed corners
  // (four once the quad is complete); drag corner 0-3 is a corner, 4 the whole quad.
  std::vector<QPointF> perspective_crop_points_;
  bool perspective_crop_dragging_out_{false};
  QPoint perspective_crop_press_widget_point_;
  QPointF perspective_crop_anchor_document_;
  QPointF perspective_crop_hover_document_;
  int perspective_crop_drag_part_{-1};
  QPointF perspective_crop_drag_start_point_;
  std::array<QPointF, 4> perspective_crop_drag_start_quad_{};
  std::optional<std::array<QPointF, 4>> perspective_crop_clicked_quad_;  // as crop_clicked_rect_
  QPointF perspective_crop_rotate_center_;
  double perspective_crop_rotate_start_degrees_{0.0};
  bool perspective_crop_show_grid_{true};
  std::function<void(std::array<QPointF, 4>)> perspective_crop_commit_requested_callback_;
  // Gradient Fill handle drag (GitHub issue 663): the layer, the bounds the placement is
  // measured over, the gradient at the press and as edited, the part grabbed (its stop index
  // follows the stop through re-sorting), and whether the pointer has left the press point
  // or pulled the stop off the line to delete it.
  struct GradientFillHandleDrag {
    LayerId layer_id{0};
    Rect bounds;
    LayerStyleGradient original;
    LayerStyleGradient current;
    GradientHandlePart part;
    int current_index{-1};
    QPointF press_widget;
    QPointF press_document;
    QPointF pointer_widget;
    GradientFillLine press_line;
    bool moved{false};
    bool removing{false};
    bool previewed{false};
    // The gradient last handed to the preview callback, and whether a newer one waits for
    // the throttle (at most one preview per kGradientPreviewIntervalMs; the first at once).
    LayerStyleGradient previewed_gradient;
    bool preview_scheduled{false};
    std::uint64_t serial{0};
    GradientHandleTarget target{GradientHandleTarget::Fill};
  };
  std::optional<GradientFillHandleDrag> gradient_handle_drag_;
  // The view-resolution preview on screen (show_gradient_fill_view_preview): the gradient it
  // shows, the composite level it was rendered at, and its patches (full-resolution document
  // rectangles; the images are at `level`). `held` keeps it after the commit until the
  // render settles, through document notifications that leave the committed layer as it
  // is (its revisions at the commit).
  struct GradientFillViewPreview {
    LayerId layer_id{0};
    LayerStyleGradient gradient;
    int level{0};
    std::vector<RenderedDocumentPatch> patches;
    // A mask drag in the mask's overlay view: the previewed mask's red over the patches' area.
    // Apart from the patches, which soft proofing converts and the overlay is not part of.
    RenderedDocumentPatch mask_overlay;
    bool held{false};
    std::uint64_t held_render_revision{0};
    std::uint64_t held_content_revision{0};
    // Held for a commit the host has not written yet (gradient_pending_commit_): it stays
    // through every notification and a settled render, and is rendered again when the view
    // it was made for changes.
    bool awaiting_commit{false};
    Rect gradient_bounds;
    QTransform view;
    QSize view_size;
    // A Gradient tool drag in progress (not a handle edit): its two document points. The
    // handles do not follow it.
    bool drag{false};
    QPoint drag_from;
    QPoint drag_to;
    // What the drag was rendered for: a change of the edit target or of the mask's view in
    // the middle of the drag renders it again (or drops it).
    LayerEditTarget drag_target{LayerEditTarget::Content};
    MaskDisplayMode drag_mask_view{MaskDisplayMode::None};
  };
  std::optional<GradientFillViewPreview> gradient_view_preview_;
  std::optional<DocumentPreview> document_preview_;
  std::shared_ptr<const Document> document_preview_requested_;
  std::uint64_t document_preview_generation_{0};
  bool document_preview_in_flight_{false};
  bool document_preview_held_{false};
  bool document_preview_released_{false};
  // The commit the host is baking in the background: an existing fill's new gradient, or a
  // new layer on its way (layer_id 0).
  struct GradientFillPendingCommit {
    LayerId layer_id{0};
    LayerStyleGradient gradient;
    Rect gradient_bounds;
    bool new_layer{false};
  };
  std::optional<GradientFillPendingCommit> gradient_pending_commit_;
  std::function<void()> gradient_fill_pending_flush_callback_;
  // The fill's raster for those previews, allocated once and written again by each.
  PixelBuffer gradient_view_preview_raster_;
  // The document those previews composite: a copy at `level` without the fill's raster,
  // valid until the document next changes.
  struct GradientFillViewPreviewSource {
    LayerId layer_id{0};
    int level{0};
    // Whether the layer's own raster was left out (a fill: every preview supplies it) or
    // kept (Pixels mode paints over it, a mask drag leaves it alone).
    bool keeps_layer_pixels{false};
    // A mask drag (GitHub #762): the copy's layer holds the previewed mask over `mask_rect`
    // (source pixels), `mask_before` the mask from before the drag in the same layout, and
    // `mask_affected` the part the release may write (the canvas, or the selection's
    // rectangle).
    bool mask{false};
    PixelBuffer mask_before;
    QRect mask_rect;
    QRect mask_affected;
    Document document;
    // The selection's coverage over `selection_rect` (source pixels), for Pixels mode.
    std::vector<std::uint8_t> selection_alpha;
    QRect selection_rect;
  };
  std::optional<GradientFillViewPreviewSource> gradient_view_preview_source_;
  // The preview of a Fill Layer mode drag kept after its release: the drag's two document
  // points. `settled` once the host has made its change; from then on it lasts while the
  // layer it stands in for keeps the revisions it had, until the render settles.
  struct GradientFillDragHold {
    QPoint start;
    QPoint end;
    bool document_changed{false};
    bool settled{false};
    LayerId layer_id{0};
    std::uint64_t render_revision{0};
    std::uint64_t content_revision{0};
  };
  std::optional<GradientFillDragHold> gradient_drag_hold_;
  bool gradient_view_preview_enabled_{qEnvironmentVariable("PATCHY_GRADIENT_VIEW_PREVIEW") != QLatin1String("0")};
  std::uint64_t gradient_handle_drag_serial_{0};
  QElapsedTimer gradient_handle_preview_clock_;
  GradientHandlePart gradient_handle_hover_;
  GradientHandleCursor gradient_handle_cursor_{GradientHandleCursor::None};
  bool gradient_handles_forced_{false};
  GradientHandleTarget gradient_handles_preferred_{GradientHandleTarget::Fill};
  // The selected stop (a click on it selects it): its layer, list, index and gradient.
  struct GradientStopSelection {
    LayerId layer_id{0};
    bool alpha{false};
    int index{-1};
    GradientHandleTarget target{GradientHandleTarget::Fill};
  };
  std::optional<GradientStopSelection> gradient_stop_selection_;
  // The open opacity popup's edit: the layer and gradient it started from, the opacity stop it
  // edits (-1: one is inserted at `location` on commit), the value shown, and the preview serial.
  struct GradientOpacityEdit {
    LayerId layer_id{0};
    LayerStyleGradient original;
    int alpha_index{-1};
    float location{0.0F};
    int initial_percent{100};
    int percent{100};
    bool previewed{false};
    bool finished{false};
    std::uint64_t serial{0};
    QPointer<QWidget> popup;
    GradientHandleTarget target{GradientHandleTarget::Fill};
  };
  std::optional<GradientOpacityEdit> gradient_opacity_edit_;
  GradientFillEditCallback gradient_fill_edit_callback_;
  std::function<void(LayerId, int, GradientHandleTarget)> gradient_fill_stop_color_requested_callback_;
  // A shape tool's resize-handle drag (GitHub issue 690), from the press to the release.
  struct ShapeResizeDrag {
    // True for the pending pixel shape's box (no layer, no callback): the drag edits the
    // pending shape itself, and its Move handle is a press inside the box.
    bool pixel_shape{false};
    LayerId layer_id{0};
    // Path mode: the work or saved path the box belongs to (no layer).
    std::optional<DocumentPathId> document_path;
    TransformHandle handle{TransformHandle::None};
    QRectF start_rect;    // the box at the press
    QRectF current_rect;  // the box now
    // The box's angle at the press and now, in degrees: a pending pixel shape keeps its own,
    // a layer's or a path's box starts at 0 and a Rotate drag turns it.
    double start_angle{0.0};
    double angle{0.0};
    QPointF press_widget;
    QPointF press_document;
    QPointF pointer_widget;
    QPointF grab_offset;  // document offset from the press to the grabbed side
    bool moved{false};
    bool previewed{false};
    std::uint64_t serial{0};
  };
  std::optional<ShapeResizeDrag> shape_resize_drag_;
  std::uint64_t shape_resize_drag_serial_{0};
  // The box draw_shape_resize_frame last painted, and its angle (refresh_shape_resize_box).
  mutable std::optional<QRectF> shape_resize_painted_rect_;
  mutable double shape_resize_painted_angle_{0.0};
  ShapeResizeCallback shape_resize_callback_;
  // A drag of one of a live Polygon's or Line's two points, from the press to the release.
  struct ShapePointDrag {
    LayerId layer_id{0};
    ShapePointsKind kind{ShapePointsKind::Polygon};
    ShapePoint point{ShapePoint::None};
    patchy::LiveShapeParams start;    // the component at the press
    patchy::LiveShapeParams current;  // the component now
    QPointF press_widget;
    QPointF press_document;
    QPointF pointer_widget;  // where the pointer is now, for Shift pressed or let go there
    QPointF grab_offset;  // document offset from the press to the grabbed point
    // A polygon's center drag: the polygon's bounds at the press, the snap scan's source.
    std::vector<QRectF> snap_sources;
    bool moved{false};
    bool previewed{false};
    std::uint64_t serial{0};
  };
  std::optional<ShapePointDrag> shape_point_drag_;
  // A drag of a live polygon's center point: it moves the whole shape, so it snaps and
  // shows the alignment guides like every whole-shape drag (GitHub issue 695).
  [[nodiscard]] bool shape_center_drag_active() const noexcept {
    return shape_point_drag_.has_value() && shape_point_drag_->kind == ShapePointsKind::Polygon &&
           shape_point_drag_->point == ShapePoint::First;
  }
  // A drag of a live polygon's vertex point: the only drag point Shift changes (GitHub #815).
  [[nodiscard]] bool shape_vertex_drag_active() const noexcept {
    return shape_point_drag_.has_value() && shape_point_drag_->kind == ShapePointsKind::Polygon &&
           shape_point_drag_->point == ShapePoint::Second;
  }
  // A drag of a live line's end (GitHub issue 864): its snapped end shows the guide.
  [[nodiscard]] bool shape_line_end_drag_active() const noexcept {
    return shape_point_drag_.has_value() && shape_point_drag_->kind == ShapePointsKind::Line;
  }
  // A shape tool's drawing drag (GitHub issue 864); the Gradient tool's drag is not a shape.
  [[nodiscard]] bool shape_draw_snap_guides_active() const noexcept {
    return drawing_shape_ && !spacebar_repositioning_drag_rect_ &&
           (tool_ == CanvasTool::Line || tool_ == CanvasTool::Rectangle || tool_ == CanvasTool::Ellipse ||
            tool_ == CanvasTool::Polygon || tool_ == CanvasTool::CustomShape);
  }
  // A box handle drag of a Rectangle, Ellipse or Custom Shape or of the pending pixel
  // shape, or that shape's inside drag (GitHub issue 864 follow-up); the rotate shows none.
  [[nodiscard]] bool shape_box_drag_shows_guides() const noexcept {
    return shape_resize_drag_.has_value() && shape_resize_drag_->handle != TransformHandle::Rotate;
  }
  // A Free Transform session's move or resize drag (GitHub issue 878); the rotate and the
  // skew, distort and perspective drags show none.
  [[nodiscard]] bool free_transform_drag_shows_guides() const noexcept {
    return transforming_layer_ && dragging_transform_ && transform_drag_kind_ == TransformDragKind::Scale &&
           transform_drag_handle_ != TransformHandle::None && transform_drag_handle_ != TransformHandle::Rotate;
  }
  // A Move drag, a whole-shape path drag, a polygon's center drag, a line's end drag, a
  // shape box drag, a shape drawing drag or a Free Transform drag owns the alignment guides.
  [[nodiscard]] bool move_snap_guides_owned() const noexcept {
    return moving_layer_ || path_drag_mode_ == PathEditDrag::Anchors || shape_center_drag_active() ||
           shape_line_end_drag_active() || shape_box_drag_shows_guides() || shape_draw_snap_guides_active() ||
           free_transform_drag_shows_guides();
  }
  ShapePoint shape_point_hover_{ShapePoint::None};
  // Where draw_shape_points last painted the two points, in widget coordinates.
  mutable std::optional<std::pair<QPointF, QPointF>> shape_points_painted_;
  ShapePointCallback shape_point_callback_;
  // gradient_fill_alignment_bounds rasterizes the path: kept per layer and revision.
  struct GradientHandleBoundsCache {
    LayerId layer_id{0};
    std::uint64_t render_revision{0};
    std::uint64_t content_revision{0};
    std::int32_t canvas_width{0};
    std::int32_t canvas_height{0};
    Rect bounds;
    GradientHandleTarget target{GradientHandleTarget::Fill};
  };
  mutable std::optional<GradientHandleBoundsCache> gradient_handle_bounds_cache_;
  // Ruler state, document space. The drag part is what the press grabbed (None: no
  // drag); a new line drags its End, a new protractor leg its Second.
  std::optional<RulerLine> ruler_line_;
  RulerPart ruler_drag_part_{RulerPart::None};
  std::optional<RulerLine> ruler_drag_start_line_;
  QPointF ruler_drag_start_point_;
  std::function<void()> ruler_changed_callback_;
  // Set while Straighten Layer opens its Free Transform session: the whole layer turns,
  // never just the selected pixels (floating_selection_rect_for_layer).
  bool transform_ignores_selection_{false};
  // Set while set_layer_frame runs its session: linked layers follow even with a pixel
  // selection (collect_free_transform_targets).
  bool transform_takes_whole_layers_{false};
  // Artboard tool gesture state (canvas_widget_artboard.cpp), document space.
  enum class ArtboardDragMode { None, Create, Move, Resize };
  ArtboardDragMode artboard_drag_mode_{ArtboardDragMode::None};
  std::optional<LayerId> artboard_drag_id_;
  TransformHandle artboard_drag_handle_{TransformHandle::None};
  QRect artboard_drag_start_rect_;
  QRect artboard_drag_rect_;
  QPoint artboard_drag_anchor_document_;
  QPointF artboard_drag_start_point_;
  QPoint artboard_press_widget_point_;
  bool artboard_drag_moved_{false};
  bool artboard_drag_duplicate_{false};
  // The drag state shows a field scrub's preview_artboard_rect, not a mouse drag.
  bool artboard_field_preview_{false};
  // The artboard's pixels at the start of a move, drawn at the moving rect.
  QImage artboard_drag_ghost_;
  // What the canvas shows where the moving artboard was (it, hidden): the drag shows the
  // artboard leaving its place, not a copy over the original.
  QImage artboard_drag_vacated_;
  QSize artboard_default_size_{1080, 1080};
  std::function<void(const ArtboardEditRequest&)> artboard_edit_requested_callback_;
  std::function<void(const std::vector<LayerId>&)> layers_moved_callback_;
  bool artboard_auto_nest_{true};
  // The Move drag's re-nesting roots (artboard_nest_roots, taken at drag start) and the
  // cached re-nested patch source (see move_patch_source).
  std::vector<LayerId> move_nest_root_ids_;
  std::vector<ArtboardNestMove> move_nest_preview_moves_;
  std::optional<Document> move_nest_preview_document_;
  int move_nest_preview_document_level_{-1};
  const Document* move_nest_preview_document_base_{nullptr};
  // The Move drag's travelling masks and the cached source with them placed
  // (moved_masks_source).
  std::vector<MovingMask> moving_masks_;
  bool moving_layers_pass_still_mask_{false};
  std::optional<Document> move_mask_preview_document_;
  int move_mask_preview_document_level_{-1};
  const Document* move_mask_preview_document_base_{nullptr};
  QPoint move_mask_preview_delta_;
  // Patch tool state (canvas_widget_patch_tool.cpp). The drag latches a frozen
  // snapshot, the selection's soft mask, and the doc-space outline path; the
  // preview blits the snapshot translated by the cumulative delta.
  PatchToolMode patch_tool_mode_{PatchToolMode::Source};
  bool patch_tool_transparent_{false};
  ContentAwareMoveMode content_aware_move_mode_{ContentAwareMoveMode::Move};
  ContentAwareMoveDestination content_aware_move_destination_{ContentAwareMoveDestination::CurrentLayer};
  bool content_aware_move_object_selection_{false};
  bool patch_tool_dragging_{false};
  // Latched at the press: the drag belongs to Content-Aware Move, not Patch.
  bool patch_tool_drag_content_aware_move_{false};
  QPoint patch_tool_drag_origin_;
  QPoint patch_tool_drag_delta_;
  QImage patch_tool_source_image_;
  QImage patch_tool_drag_mask_;
  QRect patch_tool_drag_mask_bounds_;
  QPainterPath patch_tool_outline_path_;
  QImage patch_tool_drag_proxy_image_;
  bool moving_selection_{false};
  bool zooming_{false};
  // Scrubby Zoom sub-state of zooming_: armed by the press when the option is
  // on, started once travel passes kZoomClickSlopPx (a shorter press stays a
  // click). Shares zoom_drag_anchor_widget_ / zoom_drag_last_pos_ with the pen
  // ZoomCanvas drag; the two gestures never overlap.
  bool zoom_scrubbing_{false};
  bool zoom_scrub_started_{false};
  // The Hand's left-button drag in flight and what it is doing (HandDragMode). Pan also sets
  // panning_, as a middle-button or pen pan does with the mode at None; ZoomRect shares
  // zoom_start_ / zoom_current_ with the Zoom tool's marquee, ZoomScrub
  // zoom_drag_anchor_widget_ / zoom_drag_last_pos_ with Scrubby Zoom, Rotate rotating_view_ and
  // its state with the Rotate View tool. The drag never reaches the tool, also when Space comes
  // up before the button.
  HandDragMode hand_drag_mode_{HandDragMode::None};
  // The live zoom was asked for with Alt (the magnifier shows the minus, as the hover does).
  bool hand_drag_alt_{false};
  // The press: its point, its click step, and whether the pointer has been
  // kZoomClickSlopPx away from it since. Until then the release is that click and the live
  // zoom waits; afterwards the release adds no click step.
  QPoint hand_drag_press_pos_{};
  HandDragClick hand_drag_click_{HandDragClick::None};
  bool hand_drag_travelled_{false};
  static constexpr int kZoomClickSlopPx = 8;
  QPoint zoom_start_{};
  QPoint zoom_current_{};
  QPolygon lasso_points_;
  // Magnetic Lasso hover-trace state. The trace runs with the mouse button UP (click to
  // start, click for a manual anchor, Backspace to pop, double-click/Enter/click-near-start
  // to close, Escape to cancel); magnetic_source_image_ keeps the trace-start composite
  // alive for the engine's non-owning buffer.
  bool magnetic_lassoing_{false};
  QVector<QPoint> magnetic_anchors_;
  QVector<int> magnetic_anchor_path_index_;  // index of each anchor in magnetic_committed_path_
  QPolygon magnetic_committed_path_;
  QPolygon magnetic_live_path_;
  QImage magnetic_source_image_;
  patchy::LiveWireEngine magnetic_engine_;
  int magnetic_lasso_width_{10};
  int magnetic_lasso_edge_contrast_{10};
  int magnetic_lasso_frequency_{57};
  // Polygonal Lasso session (also the Lasso's Alt-release switch). polygon_lasso_points_ is
  // the placed outline, vertices plus any Alt freehand runs; polygon_lasso_vertices_ indexes
  // each placed vertex in it so Backspace drops a vertex with its run. The rubber band
  // (last point to polygon_lasso_cursor_) is preview only.
  bool polygon_lassoing_{false};
  bool polygon_lasso_from_lasso_{false};
  bool polygon_lasso_button_down_{false};
  bool polygon_lasso_freehand_run_{false};  // the held button has added freehand points
  QPolygon polygon_lasso_points_;
  QVector<int> polygon_lasso_vertices_;
  QPoint polygon_lasso_cursor_;
  // Freehand Lasso: Alt counts as the polygon switch only once pressed after the drag began;
  // Alt held from the press is Subtract (the marquee's Alt latch).
  bool lasso_alt_at_press_{false};
  bool lasso_alt_released_since_press_{false};
  QRegion selection_;
  QRegion selection_display_region_;
  QRect selection_mask_bounds_;
  QImage selection_mask_alpha_;
  QRegion last_cleared_selection_;
  QRegion last_cleared_selection_display_region_;
  QRect last_cleared_selection_mask_bounds_;
  QImage last_cleared_selection_mask_alpha_;
  std::optional<MarqueeShape> last_cleared_marquee_shape_;
  QRegion selection_before_edit_;
  QRegion selection_display_region_before_edit_;
  QRect selection_mask_before_edit_bounds_;
  QImage selection_mask_before_edit_alpha_;
  std::optional<MarqueeShape> marquee_shape_before_edit_;
  std::optional<MarqueeShape> marquee_shape_;
  // A handle drag on the remembered marquee shape (None when idle).
  TransformHandle marquee_resize_handle_{TransformHandle::None};
  QRect marquee_resize_start_rect_;
  // The rect the drag last applied; Space repositions from here and moves
  // marquee_resize_start_rect_ along so the resize resumes in place.
  QRect marquee_resize_current_rect_;
  // Space held during a marquee or crop handle drag: the rect and the drag's
  // start rect as they were when Space went down (the two gestures never
  // overlap, so they share the storage).
  QRect spacebar_reposition_start_marquee_rect_;
  QRect spacebar_reposition_start_marquee_start_rect_;
  bool selection_edges_visible_{true};
  bool show_selection_edges_{true};
  bool extras_visible_{true};
  std::uint32_t extras_covered_{kAllViewExtras};
  bool quick_mask_active_{false};
  bool quick_mask_selected_areas_{false};
  QColor quick_mask_overlay_color_{255, 0, 0};  // color-literal-ok: the user's Quick Mask color, red by default
  int quick_mask_overlay_opacity_{50};
  PixelBuffer quick_mask_pixels_;
  std::uint64_t quick_mask_revision_{0};
  QColor quick_mask_saved_primary_{Qt::black};
  QColor quick_mask_saved_secondary_{Qt::white};
  std::optional<SelectionSnapshot> quick_mask_edit_before_;
  QString quick_mask_edit_label_;
  QRegion quick_mask_edit_dirty_;
  PixelBuffer smart_filter_mask_pixels_;
  LayerId smart_filter_mask_owner_id_{0};
  std::uint64_t smart_filter_mask_revision_{0};
  std::optional<PixelBuffer> smart_filter_mask_edit_before_;
  QString smart_filter_mask_edit_label_;
  QRegion smart_filter_mask_edit_dirty_;
  bool rulers_visible_{false};
  MeasurementUnit ruler_unit_{MeasurementUnit::Pixels};
  std::function<void(MeasurementUnit)> ruler_unit_change_requested_callback_;
  std::optional<QColor> backdrop_color_override_;
  std::function<void(std::optional<QColor>)> backdrop_color_change_requested_callback_;
  std::function<void()> custom_backdrop_color_requested_callback_;
  bool grid_visible_{false};
  // What the Painted Pixel Outline's scan of the layer depends on.
  struct PaintedPixelsKey {
    LayerId layer{};
    std::uint64_t pixel_revision{0};
    std::uint64_t mask_revision{0};  // 0 without a mask
    QRect local_rect;                // the scanned part, in layer coordinates
    QPoint mask_offset;              // from the layer's corner
    QPoint vector_mask_offset;

    friend bool operator==(const PaintedPixelsKey&, const PaintedPixelsKey&) = default;
  };
  struct PaintedPixels {
    std::optional<PaintedPixelsKey> key;
    QPoint document_origin;  // where the scanned part's corner is
    std::shared_ptr<const PixelPresence> presence;
  };
  // What its drawn frame depends on besides the scan.
  struct PaintedPixelFrameKey {
    QPoint document_origin;
    QRectF target_rect;  // the document on screen, upright
    QTransform view;
    QSize size;
    double device_pixel_ratio{1.0};
    int width{1};  // device pixels
    QRgb color{0};
    bool deep_zoom{false};

    friend bool operator==(const PaintedPixelFrameKey&, const PaintedPixelFrameKey&) = default;
  };
  struct PaintedPixelFrame {
    std::optional<PaintedPixelFrameKey> key;
    QImage image;
    QPoint device_origin;
  };
  // The layer to outline now, or null when nothing is drawn.
  [[nodiscard]] const Layer* painted_pixel_outline_layer() const;
  // Brings the scan up to date; true when the outline changed.
  bool sync_painted_pixels(const Layer& layer);
  void draw_painted_pixel_outline(QPainter& painter, const QRectF& target_rect);
  [[nodiscard]] QImage render_painted_pixel_outline(const PaintedPixelFrameKey& frame, QPoint& device_origin) const;
  bool painted_pixel_outline_visible_{false};
  bool painted_pixel_outline_suspended_{false};
  bool painted_pixel_outline_shown_{false};  // what the last paint did
  PaintedPixelOutlineStyle painted_pixel_outline_style_;
  PaintedPixels painted_pixels_;
  PaintedPixelFrame painted_pixel_frame_;
  bool pixel_grid_visible_{true};
  int pixel_grid_min_zoom_percent_{kDefaultPixelGridMinZoomPercent};
  bool guides_visible_{true};
  bool guides_locked_{false};
  bool snap_enabled_{true};
  bool snap_to_guides_{true};
  bool snap_to_grid_{true};
  bool snap_to_document_{true};
  bool snap_to_layers_{true};
  bool snap_to_selection_{true};
  int grid_subdivisions_{4};
  int grid_style_{0};
  QColor grid_color_{78, 154, 255, 105};
  QColor guide_color_{255, 70, 180, 230};
  int selected_guide_index_{-1};
  bool dragging_guide_{false};
  bool creating_guide_{false};
  bool guide_drag_remove_{false};
  GuideOrientation guide_drag_orientation_{GuideOrientation::Vertical};
  std::int32_t guide_drag_position_32_{0};
  GuideOrientation guide_drag_original_orientation_{GuideOrientation::Vertical};
  std::int32_t guide_drag_original_position_32_{0};
  // Moving an existing guide: where the press landed on the guide's axis and how far the
  // guide sat from it, so the guide keeps its grab point instead of jumping to the pointer
  // and a press that never moves leaves a fractional (PSD-loaded) position alone.
  QPoint guide_drag_press_widget_;
  double guide_drag_grab_offset_{0.0};
  SelectionMode selection_operation_{SelectionMode::Replace};
  QBasicTimer selection_timer_;
  int selection_dash_offset_{0};
  bool selection_outline_hidden_for_testing_{false};
  // Marching-ants caches, rebuilt lazily inside const paint code (same pattern
  // as the mutable brush-outline caches above): document-space contour loops
  // (stale when selection_outline_dirty_; only used at zoom >= 1 — below that
  // the outline is retraced at device resolution) and the device-space paths
  // built for the zoom/pan/viewport key stored alongside them.
  mutable std::vector<OutlineLoop> selection_outline_loops_;
  mutable bool selection_outline_dirty_{true};
  mutable int selection_outline_trace_count_{0};
  bool selection_fast_paths_{true};
  // Offset of the current selection from the region the loops were traced
  // from, set by shift_selection_outline during a selection drag (issue 603).
  mutable QPoint selection_outline_offset_;
  // Below 100%: the last device-resolution trace, kept only when it covers the
  // whole selection (it lay inside the viewport), so a drag can move it; it is
  // valid for the zoom and pan it was traced at.
  mutable std::vector<OutlineLoop> selection_outline_device_loops_;
  mutable bool selection_outline_device_valid_{false};
  mutable double selection_outline_device_zoom_{0.0};
  mutable QPointF selection_outline_device_pan_;
  mutable QPoint selection_outline_device_offset_;
  mutable SelectionOutlineScreenPaths selection_outline_screen_paths_;
  mutable bool selection_outline_screen_valid_{false};
  mutable double selection_outline_screen_zoom_{0.0};
  mutable QPointF selection_outline_screen_pan_;
  mutable double selection_outline_screen_angle_{0.0};
  mutable int selection_outline_screen_flips_{0};
  mutable QRect selection_outline_screen_viewport_;
  // Rasterized selection_ for the per-pixel lookups behind selection_alpha_at
  // when the region holds more than a few rectangles: QRegion::contains scans
  // every rectangle, so a wand selection of a background around a subject
  // (thousands of row spans) made a 1.5 Mpx fill take about 45 s (GitHub
  // issue 34). One bit per pixel over selection_lookup_bounds_, built on first
  // use under selection_lookup_mutex_ (render/filter workers may query it in
  // parallel), and dropped by invalidate_selection_outline() with the outline
  // caches, which every selection write already calls.
  mutable std::vector<std::uint8_t> selection_lookup_bits_;
  mutable QRect selection_lookup_bounds_;
  mutable std::atomic<bool> selection_lookup_valid_{false};
  mutable std::mutex selection_lookup_mutex_;
  QBasicTimer processing_animation_timer_;
  std::vector<QPointF> preview_points_;  // document space
  std::function<void(int, QPointF, bool)> preview_point_moved_;
  int preview_point_drag_{-1};
  QPointF preview_point_drag_offset_;
  bool processing_overlay_visible_{false};
  bool processing_render_wait_active_{false};
  // A mouse release that arrived while processing_render_wait_active_ (wasm
  // delivers DOM input synchronously into the nested wait loop). Parked here
  // instead of dropped so the gesture that owns the press still ends;
  // wait_for_processing_operation replays it once the outermost wait unwinds.
  struct DeferredWaitRelease {
    QPointF position;
    QPointF global_position;
    Qt::MouseButton button{Qt::NoButton};
    Qt::MouseButtons buttons;
    Qt::KeyboardModifiers modifiers;
  };
  std::optional<DeferredWaitRelease> deferred_wait_release_;
  int preview_renders_in_flight_{0};
  int preview_render_progress_{-1};
  bool preview_render_refining_{false};
  QElapsedTimer preview_render_started_{};
  // Started when a background refresh or deferred Move commit begins with
  // nothing else of the kind in flight; invalid once both are idle.
  QElapsedTimer background_refresh_started_{};
  void note_background_refresh_state();
  int processing_operation_depth_{0};
  int processing_operation_delay_ms_{-1};  // <0 = processing_overlay_delay_ms()
  std::chrono::steady_clock::time_point processing_operation_started_{};
  bool processing_operation_owns_overlay_{false};
  QString processing_overlay_message_{};
  int processing_animation_frame_{0};
  StrokePixelMap<std::uint8_t> brush_stroke_pixels_;
  StrokePixelMap<float> brush_stroke_alpha_caps_;  // mask brush + clone max-cap
  StrokePixelMap<float> brush_stroke_accumulated_alpha_;
  StrokePixelMap<float> brush_stroke_union_coverage_;
  std::unordered_map<std::uint64_t, EditColor> brush_stroke_wet_edge_primary_;
  QRect brush_stroke_wet_edge_pending_rect_{};
  std::optional<QPointF> brush_stroke_last_stamp_position_;
  // Where this stroke's last procedural hard round segment ended. Its end disk is fully painted,
  // so the next segment from that point skips it (EditOptions::stroke_covered_disk, GitHub
  // issue 135).
  struct HardRoundSegmentEnd {
    QPointF point;
    int radius{0};
    EditColor primary{};
    bool erase{false};
  };
  std::optional<HardRoundSegmentEnd> brush_stroke_hard_round_end_;
  bool hard_round_skip_enabled_{true};
  bool banded_brush_dabs_enabled_{true};
  bool brush_dab_batching_enabled_{true};
  // Dabs placed but not painted yet (queue_batched_brush_dab) and the options they share.
  struct BrushDabBatch {
    std::vector<patchy::BrushDabWalk> dabs;
    EditOptions options;
    bool erase{false};
  };
  std::optional<BrushDabBatch> brush_dab_batch_;
  // Above 0 while a mouse move's stroke samples run (mouseMoveEvent).
  int brush_dab_batch_depth_{0};
  // install_brush_stroke_compositor gave the options its plain snapshot writer and gate (not
  // Pattern Stamp's, not the Opacity-0 no-op), the pair draw_banded_brush_dab reproduces.
  bool brush_stroke_plain_writer_installed_{false};
  // Where this stroke's last Clone/Healing stamp segment ended and the round brush it used.
  // The next segment from that point skips the pixels it cannot change (CloneSegmentRows,
  // GitHub issue 597).
  struct CloneSegmentEnd {
    QPoint point;
    int radius{0};
    int softness{0};
    OpacityValue opacity;
  };
  std::optional<CloneSegmentEnd> clone_stroke_segment_end_;
  bool clone_stamp_skip_enabled_{true};
  // Where this stroke's last mask brush segment ended and the round brush it used. The next
  // segment from that point skips the disk that end covered in full (draw_mask_brush_segment,
  // GitHub issue 728).
  struct MaskSegmentEnd {
    QPointF point;
    int radius{0};
    int softness{0};
    OpacityValue opacity;
  };
  std::optional<MaskSegmentEnd> mask_stroke_segment_end_;
  bool mask_brush_fast_walk_enabled_{true};
  // What the mask brush segments of the mouse move being handled changed, kept tighter than
  // their bounding boxes (GitHub issue 728): a big brush moving a little changes a thin crescent
  // whose bounding box is half the brush, and a masked layer composites on the slow path. Per
  // band of rows (the key is y >> mask_stroke_dirty_band_shift_, about a tenth of the brush):
  // the rows changed and up to kMaskStrokeDirtyPieces column intervals (closed, apart,
  // ascending).
  struct MaskStrokeDirtyBand {
    int top{0};
    int bottom{0};
    std::vector<std::pair<int, int>> columns;
  };
  static constexpr std::size_t kMaskStrokeDirtyPieces = 3;
  std::map<int, MaskStrokeDirtyBand> mask_stroke_dirty_bands_;
  // The union of the dirty rects those segments returned: the region stands in for them only
  // while it has the same bounds.
  QRect mask_stroke_dirty_bounds_{};
  bool mask_stroke_dirty_collecting_{false};
  int mask_stroke_dirty_band_shift_{6};
  void begin_mask_stroke_dirty_collection();
  void add_mask_stroke_dirty_span(int y, int left, int right);
  // The collected bands as a region. Empty when they do not account for `bounds`, come to too
  // many rects, or would not at least halve `sample_area`, the pixels the samples' own boxes
  // redraw (small brushes: more rects cost more than they save).
  [[nodiscard]] QRegion mask_stroke_dirty_region(const QRect& bounds, std::int64_t sample_area) const;
  bool retouch_snapshot_cache_reuse_enabled_{true};
  RetouchPressTimings last_retouch_press_timings_{};
  bool lazy_clone_source_enabled_{true};
  // Set by a Clone press so its first stamp times the layer detach on its own.
  bool retouch_press_times_layer_detach_{false};
  double brush_stroke_distance_since_last_stamp_{0.0};
  patchy::SmudgeState smudge_state_;
  QImage clone_source_cache_{};
  // What a lazy clone_source_cache_ is filled from (take_clone_source_snapshot). `held`
  // shares the render cache from the press; render-cache patches fill the tiles they
  // overwrite first, so `held` keeps the press's composite everywhere outside the filled
  // tiles. `held_layer` is the active layer at the press (Current Layer sampling).
  struct LazyCloneSource {
    QImage held;
    std::optional<Layer> held_layer;
    std::vector<std::uint8_t> filled;
    int tiles_x{0};
    int tiles_y{0};
  };
  std::optional<LazyCloneSource> lazy_clone_source_;
  // The Clone/Healing source of a 16/32-bit document at its depth (canvas-sized RGBA,
  // native domain), beside the 8-bit cache above (docs/high-bit-depth.md).
  PixelBuffer clone_source_deep_{};
  bool clone_source_set_{false};
  bool clone_aligned_{true};
  bool clone_aligned_offset_set_{false};
  // Clone source settings (GitHub issue 424). The active slot's values live in the
  // clone_source_* members above; the array keeps the others.
  patchy::CloneSourceTransform clone_source_transform_{};
  int clone_source_slot_{0};
  std::array<CloneSourceSlot, kCloneSourceSlotCount> clone_source_slots_{};
  // The stroke in flight's destination-to-source mapping, built at the press (identity
  // for the Healing Brush).
  patchy::CloneSourceMapping clone_stroke_mapping_{};
  bool clone_overlay_shown_{true};
  int clone_overlay_opacity_{100};
  mutable QRect clone_overlay_drawn_rect_{};
  bool clone_overlay_alt_held_{false};
  bool brush_overlay_shown_{false};
  bool brush_outline_shown_{true};
  int brush_overlay_opacity_{100};
  mutable QRect brush_overlay_drawn_rect_{};
  mutable QImage brush_overlay_image_;  // the dab at brush_overlay_image_scale_ pixels per document pixel
  mutable QString brush_overlay_key_;
  mutable QPointF brush_overlay_image_center_{};  // the dab position inside brush_overlay_image_
  mutable double brush_overlay_image_scale_{1.0};
  std::function<void()> clone_source_changed_callback_;
  std::optional<PatternResource> pattern_stamp_pattern_;
  bool pattern_stamp_aligned_{true};
  std::optional<QPoint> pattern_stamp_origin_;
  int healing_diffusion_{5};
  HealingMode healing_mode_{HealingMode::Normal};
  // The Healing Brush stroke in flight (not Replace): the layer pixels and bounds at the
  // press and the union of what the raw-source preview wrote.
  bool healing_membrane_stroke_{false};
  std::optional<PixelBuffer> healing_stroke_original_pixels_;
  Rect healing_stroke_original_bounds_{};
  QRect healing_stroke_footprint_;
  // The folded modifiers of the key event being handled, for the Clone/Healing cursor and
  // the painting and selection tools' temporary Move cursor.
  std::optional<Qt::KeyboardModifiers> retouch_cursor_modifier_override_;
  // A painting tool's Ctrl press that has not dragged yet (begin_paint_temporary_move).
  struct PaintCtrlClick {
    QPoint document_point;
    QPoint widget_point;
  };
  std::optional<PaintCtrlClick> paint_ctrl_click_;
  // The document point the Clone/Healing stroke samples now (drawn while painting).
  std::optional<QPoint> retouch_source_indicator_;
  // Shared by Clone, Healing, Spot Healing, and Patch (GitHub issue 382): All
  // Layers is the historical default.
  SampleLayers retouch_sample_layers_{SampleLayers::AllLayers};
  bool retouch_ignore_adjustments_{false};
  int local_adjustment_strength_{50};
  int smudge_strength_{50};
  LocalToneRange local_tone_range_{LocalToneRange::Midtones};
  bool local_protect_tones_{true};
  // The current stroke started with Alt held: Dodge paints as Burn, Blur as Sharpen and
  // back (GitHub #662; local_adjustment_operation).
  bool local_adjustment_alt_swap_{false};
  // Blur and Sharpen dab spacing along the stroke: whether the first dab is down, and the
  // distance travelled since the last one (blur_sharpen_brush_segment).
  // The 8-bit Dodge/Burn walk's tone curve, sampled per setting (dodge_burn_stroke_table).
  struct DodgeBurnStrokeTable {
    const std::array<double, 17>* knots{nullptr};
    bool protect_tones{false};
    std::vector<double> lightness_change;  // by 54R + 183G + 19B, Protect Tones on
    std::array<std::uint8_t, 256> channel{};  // adjusted byte by channel byte, Protect Tones off
  };
  DodgeBurnStrokeTable dodge_burn_stroke_table_;
  bool toning_dab_placed_{false};
  double toning_dab_distance_{0.0};
  // Color Replacement (canvas_widget_color_replace.cpp): the options, and the live stroke
  // (stroke-start pixels, sample and per-pixel weights), dropped with the stroke tracking.
  patchy::ColorReplaceOptions color_replace_options_{};
  patchy::ColorReplaceSampling color_replace_sampling_{patchy::ColorReplaceSampling::Continuous};
  std::optional<patchy::ColorReplaceStroke> color_replace_stroke_;
  // Background Eraser and Magic Eraser (canvas_widget_erasers.cpp): the options, and the
  // Background Eraser's live stroke, dropped with the stroke tracking.
  patchy::BackgroundEraserOptions background_eraser_options_{};
  patchy::ColorMatchSampling background_eraser_sampling_{patchy::ColorMatchSampling::Continuous};
  std::optional<patchy::BackgroundEraserStroke> background_eraser_stroke_;
  MagicEraserOptions magic_eraser_options_{};
  SpongeMode sponge_mode_{SpongeMode::Desaturate};
  bool sponge_vibrance_{true};
  int eyedropper_sample_size_{1};
  SampleLayers eyedropper_sample_layers_{SampleLayers::AllLayers};
  bool eyedropper_picks_background_{false};
  QPoint eyedropper_hover_widget_position_{};
  bool eyedropper_hover_position_valid_{false};
  bool eyedropper_show_sample_ring_{true};
  bool sample_loupe_visible_{false};
  bool sample_loupe_hides_cursor_{false};
  QPoint sample_loupe_pointer_{};
  QColor sample_loupe_previous_color_{};
  // Display-encoded pixels of sample_loupe_source_rect_, read once per pointer move.
  QImage sample_loupe_pixels_{};
  QRect sample_loupe_view_rect_{};
  QRect sample_loupe_source_rect_{};
  QRect sample_loupe_sample_rect_{};
  PenInputSettings pen_input_settings_{};
  std::optional<PenInputSample> active_pen_input_sample_{};
  std::optional<PenInputSample> last_pen_input_sample_{};
  QElapsedTimer pen_proximity_clock_{};
  qint64 last_tablet_event_ms_{-1};
  Qt::MouseButton mouse_pen_action_button_{Qt::NoButton};
  bool handling_tablet_event_{false};
  // While a tablet move is handled: whether the window system sent it (its synthesized mouse
  // move never is spontaneous), and the pen sample of the last applied event. A move that is
  // only recorded puts that sample back, so the Airbrush, Smoothing and toning timers go on
  // painting with the pressure of the point they paint.
  bool tablet_move_spontaneous_{false};
  std::optional<PenInputSample> pen_sample_before_move_{};
  bool pen_button_suppressing_paint_{false};
  bool pen_zoom_dragging_{false};
  // Shared by the pen ZoomCanvas drag and Scrubby Zoom (canvas_widget_events.cpp).
  QPointF zoom_drag_anchor_widget_{};
  QPointF zoom_drag_last_pos_{};
  std::vector<MovingLayer> moving_layers_;
  QPoint text_rect_start_{};
  QPoint text_rect_current_{};
  std::vector<LayerId> selected_layer_ids_;
  std::optional<QRect> move_hover_outline_rect_;
  // The artboard the hover outline frames, when it frames one: its label takes the
  // selected color while hovered (GitHub issue 259).
  std::optional<LayerId> move_hover_artboard_id_;
  QPoint move_press_widget_position_{};
  QPoint move_preview_delta_{};
  std::vector<RenderedDocumentPatch> move_preview_patches_;
  std::optional<QPoint> move_preview_patches_delta_{};
  bool moving_layers_use_outline_preview_{false};
  bool move_drag_uses_proxy_preview_{false};
  // A live preview frame rendered slower than the latch threshold; the next
  // move switches to the proxy (the area gate cannot price the stack the drag
  // crosses). Persists across drags of the same moving set at the same
  // composite level (mirrors transform_live_frame_slow_): reset by
  // reset_move_live_latch() on document/tool/lock changes and by the
  // press-time key mismatch, NOT by clear_move_proxy().
  bool move_live_frame_slow_{false};
  std::uint64_t move_live_latch_key_{0};
  // Snapshot of the moving subtree at delta zero (ARGB32_Premultiplied,
  // possibly downscaled) and the canvas-clipped document rect it covers.
  QImage move_proxy_image_{};
  QRect move_proxy_document_rect_{};
  // Whether the snapshot's unclipped effect-rect union hung off the canvas at
  // build: a clipped snapshot is missing content, so it must not be retained
  // across a commit (a per-drag rebuild re-clips it fresh each time).
  bool move_proxy_rect_canvas_clipped_{false};
  // Sorted selection the retained base/proxy belong to (empty = nothing
  // retained) and the composite level they were built at.
  std::vector<LayerId> retained_move_ids_;
  int retained_move_composite_level_{-1};
  // An external document change arrived while a drag was in flight; the
  // release must not retain (the base would go stale silently).
  bool move_external_change_during_drag_{false};
  // The press matched the retained selection; counted into
  // move_preview_cache_reuses only when the press becomes a real drag.
  bool move_press_reused_retained_caches_{false};
  // Deferred Move commit (mouseReleaseEvent, September 2026): when the
  // accurate release render would block behind the processing overlay, the
  // layer bounds change at once, the last preview frame stays on screen as a
  // hold (base plus proxy or patches, mip-sized when the base was), and a
  // worker renders the accurate full-res patches from a document snapshot; a
  // queued completion lands them in the render cache. Until then the cache is
  // stale inside the job's region but never dirty: readers that need exact
  // pixels (selection engines, transform/move bases, the curves clipping
  // preview) call wait_for_move_commit_job() first while paint never waits,
  // any other document change cancels the job and folds its region
  // into that change's invalidation, and a further commit restarts one job
  // over the union of both regions.
  // An arrow-key nudge defers the same way without a hold (defer_nudge_patches). A held
  // key replaces the request faster than a render finishes, so those jobs let the render
  // in flight finish and land it (`lands_superseded`): it shows the layers where an
  // earlier nudge put them, inside a region the pending job still owns. That is only
  // sound while nothing but further nudges has touched the document, which is what
  // `chain_start` records: the generation of the first job since the last cancel.
  struct MoveCommitJob {
    std::uint64_t generation{0};
    std::uint64_t chain_start{0};
    bool lands_superseded{false};
    QRegion region{};
    std::shared_future<std::vector<RenderedDocumentPatch>> result{};
  };
  std::optional<MoveCommitJob> move_commit_job_{};
  // Brush realign job (document_changed_impl, November 2026): a dab that moves
  // the anchor of a gradient aligned to the painted layer changes that layer's
  // whole silhouette. The brush area still patches in the mouse handler; the
  // silhouette renders on a worker from a document snapshot and a queued
  // completion lands it. Areas the stroke patched after the snapshot (`newer`)
  // are left out of the landing, and an anchor that moved again (`again`)
  // starts the next pass over both when this one lands. Like the Move commit
  // job, the cache is stale inside the job's regions but never dirty:
  // wait_for_move_commit_job() waits for it too, a full refresh drops it, and
  // any change other than a further dab on the same layer cancels it and folds
  // its regions into that change's invalidation.
  struct BrushRealignJob {
    std::uint64_t generation{0};
    LayerId layer{0};
    QRegion region{};
    QRegion newer{};
    QRegion again{};
    std::shared_future<std::vector<RenderedDocumentPatch>> result{};
  };
  std::optional<BrushRealignJob> brush_realign_job_{};
  std::uint64_t brush_realign_generation_{0};
  struct MoveCommitWorker;
  std::shared_ptr<MoveCommitWorker> move_commit_worker_{};
  std::uint64_t move_commit_job_generation_{0};
  QImage move_commit_hold_base_{};
  int move_commit_hold_scale_level_{0};
  QImage move_commit_hold_proxy_{};
  QRect move_commit_hold_proxy_rect_{};
  std::optional<QRect> move_commit_hold_proxy_clip_{};
  std::vector<RenderedDocumentPatch> move_commit_hold_patches_{};
  // Delta the live preview patches were last rendered at, at either composite
  // level (move_preview_patches_delta_ is reset for scaled patches so the
  // release never reuses them; the hold may still show them).
  std::optional<QPoint> move_preview_patches_rendered_delta_{};
  QImage move_base_cache_{};
  // Level the base was composited at (preview-scaled document); 0 = full-res.
  int move_base_cache_scale_level_{0};
  // Level the live preview patches were composited at; their document_rects
  // stay full-res, the images are 2^level smaller. Scaled patches are never
  // reused for the release cache patch.
  int move_preview_patches_scale_level_{0};
  std::vector<QImage> move_base_display_mip_cache_{};
  qint64 move_base_display_mip_source_key_{0};
  // PREVIEW-ONLY scaled document cache (display-resolution compositing).
  std::optional<Document> preview_scaled_document_{};
  int preview_scaled_document_level_{0};
  std::shared_ptr<PreviewScaleCache> preview_scale_cache_{};
  // Bumped when the cache is dropped with its document, so a worker that copied the old
  // one cannot publish it back.
  std::uint64_t preview_scale_cache_epoch_{0};
  bool move_preview_in_flight_{false};
  bool move_preview_requested_{false};
  std::uint64_t move_preview_generation_{0};
  std::shared_ptr<std::atomic_bool> move_preview_cancel_{};
  // The worker in flight: its generation, selection (sorted) and composite level.
  std::uint64_t move_preview_worker_generation_{0};
  std::vector<LayerId> move_preview_worker_ids_{};
  int move_preview_worker_level_{-1};
  // A drag released while its preview worker was still rendering keeps the worker: its base
  // and proxy become that selection's retained caches, moved by what the releases since its
  // snapshot committed, or the preview of a further drag of the same selection. Everything
  // that invalidates the retained caches cancels it (cancel_move_preview).
  struct MovePreviewAdoption {
    std::uint64_t generation{0};
    QPoint committed_delta{};
  };
  std::optional<MovePreviewAdoption> move_preview_adoption_{};
  std::optional<LayerId> transform_layer_id_;
  QRectF transform_original_rect_{};
  QRectF transform_current_rect_{};
  QRectF transform_drag_start_rect_{};
  QPointF transform_drag_start_point_{};
  QPointF transform_drag_grab_offset_{};
  // A drag inside the box snaps only once the pointer has left the press by the system
  // drag distance (path_drag_snap_armed_'s rule), latched for the drag.
  bool transform_move_snap_armed_{false};
  // Skew/Distort/Perspective state: per-corner offsets in the ORIGINAL box's frame
  // and units (layer top left, top right, bottom right, bottom left), mapped through
  // the box's affine (rect, angle, flips). All zero is exactly the plain affine
  // session, which keeps every pinned commit byte unchanged.
  std::array<QPointF, 4> transform_corner_offsets_{};
  std::array<QPointF, 4> transform_drag_start_corner_offsets_{};
  // Set once Reset Rotation and Skew took the layer's own turn out: transform_source_image_ and
  // transform_original_rect_ are this drawing's, and the commit draws the layer upright again.
  std::shared_ptr<const UprightLayer> transform_upright_layer_;
  TransformDistortMode transform_distort_mode_{TransformDistortMode::None};
  TransformDragKind transform_drag_kind_{TransformDragKind::Scale};
  // The modifiers the session cursor last showed (hover or a modifier key), so a
  // cursor refresh without an event keeps the gesture hint.
  Qt::KeyboardModifiers transform_cursor_modifiers_{};
  TransformHandle transform_drag_handle_{TransformHandle::None};
  double transform_angle_{0.0};
  double transform_start_angle_{0.0};
  double transform_scale_x_sign_{1.0};
  double transform_scale_y_sign_{1.0};
  double transform_drag_start_scale_x_sign_{1.0};
  double transform_drag_start_scale_y_sign_{1.0};
  TransformInterpolation transform_interpolation_{TransformInterpolation::Bicubic};
  CanvasAnchor transform_reference_point_{CanvasAnchor::Center};
  // Application preference, pushed in from MainWindow; not per-session state, so
  // the session resets must leave it alone.
  bool shift_keeps_transform_aspect_{false};
  bool show_transform_drag_values_{true};
  bool snap_transforms_to_pixel_grid_{true};
  // Drag readout bookkeeping: the last painted panel rect (for the bounded
  // repaint union; mutable so painting can add to it), the moving set's
  // zero-delta extent captured when a Move drag starts, and the last
  // status-bar mirror text.
  mutable QRect drag_readout_dirty_rect_{};
  std::optional<QRectF> move_readout_base_rect_{};
  QString drag_readout_status_text_{};
  // Alignment guides of the live Move drag or whole-shape drag (docs/alignment.md)
  // and the widget rect they last painted, for the bounded repaint union.
  std::optional<SnapMatch> move_snap_x_{};
  std::optional<SnapMatch> move_snap_y_{};
  QRect move_snap_guides_dirty_rect_{};
  QImage transform_base_cache_{};
  std::vector<QImage> transform_base_display_mip_cache_{};
  qint64 transform_base_display_mip_source_key_{0};
  QImage transform_source_image_{};
  // transform_source_image_ as display pixels for the preview blits and the proxy: a
  // 32-bit layer's linear floats sRGB-encoded with the preview exposure. The commit keeps
  // resampling the float source. Rebuilt when the source image or the exposure changes.
  [[nodiscard]] const QImage& transform_preview_source_image() const;
  mutable QImage transform_source_display_image_{};
  mutable qint64 transform_source_display_key_{0};
  mutable float transform_source_display_exposure_{0.0F};
  // Composited preview for layers whose blend/opacity/mask/styles the plain
  // rotated blit cannot represent: patches over the transformed bounds (plus
  // effects) drawn above transform_base_cache_, replacing the historical
  // full-canvas per-mouse-move recomposite.
  std::vector<RenderedDocumentPatch> transform_preview_patches_;
  QRect transform_preview_patches_rect_{};
  QRect transform_source_local_rect_{};
  bool transform_requires_composited_preview_{false};
  // Heavy composited-preview drags latch onto a bounded low-res proxy blit
  // (blend/mask/styles approximated until release) instead of resampling and
  // patch-compositing the full transformed area per mouse-move. Sticky for
  // the rest of the drag; the proxy image persists across drags in a session.
  bool transform_drag_uses_proxy_preview_{false};
  bool transform_preview_patches_banded_{false};  // drag frames; release re-renders exactly
  std::uint64_t transform_base_generation_{0};
  bool transform_base_pending_{false};
  std::uint64_t transform_rest_generation_{0};
  bool transform_rest_pending_{false};
  // A live composited-preview refresh ran over the latch threshold; the next
  // drag move latches the proxy. Persists across drags within the session
  // (the layer stays expensive) and resets with the session state.
  bool transform_live_frame_slow_{false};
  // Session cache of the linked raster masks' non-default crops, keyed by the
  // layer content revision (mask edits and Layer Style live edits bump it, a
  // mouse-move never does). Looked up on the main thread before a preview
  // compute starts; cleared with the rest of the session state.
  std::unordered_map<LayerId, TransformLinkedMaskSource> transform_mask_sources_;
  // Level the transform base was composited at (preview-scaled document);
  // 0 = full-res.
  int transform_base_cache_scale_level_{0};
  QImage transform_proxy_image_{};
  double transform_proxy_layer_opacity_{1.0};
  // Styled twin of the proxy (request_transform_styled_proxy): the image, the document rect
  // it covers at the session's start, and the request's bookkeeping.
  QImage transform_styled_proxy_image_{};
  QRect transform_styled_proxy_rect_{};
  std::uint64_t transform_styled_proxy_generation_{0};
  bool transform_styled_proxy_pending_{false};
  bool transform_styled_proxy_requested_{false};
  // Clip-group drag preview (GitHub #398): a single target that is a clipping
  // base with nothing visible above its run draws, per drag frame, the
  // transformed source atop-composited with the clipped members' one-time
  // snapshot instead of compositing patches. Eligibility is decided with
  // transform_requires_composited_preview_; the snapshot builds at the first
  // drag frame and persists for the session.
  bool transform_clip_group_preview_possible_{false};
  bool transform_drag_uses_clip_group_preview_{false};
  QImage transform_clip_group_image_{};
  QRect transform_clip_group_rect_{};
  // Multi-target Free Transform session (folder / multi-selection). Invariant
  // while transforming_layer_: transform_layer_id_ has a value XOR
  // transform_targets_ is non-empty; the single-layer path never reads these.
  std::vector<TransformTarget> transform_targets_;
  // Free Transform of the selected pixels (GitHub issue 399; docs/free-transform-targets.md,
  // "Transforming the selected pixels"). Set while the single-layer session floats
  // the selection: transform_source_image_ is `floating` and transform_original_rect_
  // its document rect. The document is untouched until commit; previews render from
  // floating_selection_preview_document(), whose layer holds `remainder`.
  struct TransformFloatingSelection {
    PixelBuffer remainder;  // the layer's pixels with the selection lifted, over the layer bounds
    Rect remainder_bounds{};
    QImage floating;
    // The whole selection's coverage at session start (gray8 over the selection
    // bounds): the commit maps it through the session delta so the selection follows.
    PixelBuffer coverage;
    Rect coverage_bounds{};
    // Transparency lock or Background: the hole fills with the background color and
    // the commit keeps the layer's alpha and bounds.
    bool preserve_alpha{false};
  };
  std::optional<TransformFloatingSelection> transform_floating_;
  // The document rect a Free Transform of `layer` would float: the selection bounds
  // clipped to the layer's opaque pixels (empty when they do not meet). Nullopt when
  // the session takes the whole layer (no selection, Quick Mask, a mask or channel
  // edit target, text, shape and smart object layers). Bounded per call: the
  // selection's stored bounds and the revision-keyed alpha-bounds cache.
  [[nodiscard]] std::optional<QRect> floating_selection_rect_for_layer(const Layer& layer) const;
  // Lifts the selection out of `layer` for a session over `floating_rect`; reports
  // the refusal (locked pixels, nothing selected on the layer) and returns nullopt.
  [[nodiscard]] std::optional<TransformFloatingSelection> lift_floating_selection(const Layer& layer,
                                                                                QRect floating_rect);
  [[nodiscard]] Document floating_selection_preview_document() const;
  void commit_free_transform_floating();
  void commit_transform_selection();
  [[nodiscard]] bool transform_selection_source_is_current() const;
  void draw_transform_selection_outline(QPainter& painter) const;
  // The floating session of a Move drag inside the selection (GitHub issue 532): it
  // commits on release as one "Move" step and keeps the options bar on the Move row.
  bool transform_move_float_drag_{false};
  // Photoshop keeps moved pixels floating until the selection changes, so a second
  // drag reveals what the first one covered instead of cutting a second hole. After a
  // Move commit this holds the first lift and the total offset since; the next Move
  // press reuses it only while the layer (pixel revision, bounds) and the selection are
  // exactly what that commit left.
  struct MoveFloatMemory {
    const Document* document{nullptr};
    LayerId layer_id{0};
    std::uint64_t pixel_revision{0};
    Rect layer_bounds{};
    QRegion selection;
    qint64 selection_mask_key{0};
    TransformFloatingSelection lifted;  // as lifted by the first drag
    QRect floating_rect;                // lifted.floating's document rect at the first drag
    QPoint offset;                      // the whole-pixel move since the first lift
  };
  std::optional<MoveFloatMemory> move_float_memory_;
  bool transform_move_float_reused_{false};
  // Transform Selection session (begin_transform_selection): the selection as it was at
  // the start, its document-space outline for the live ants, and the coverage the commit
  // resamples. transform_selection_region_/mask_key_ detect a selection changed meanwhile.
  bool transform_selection_only_{false};
  std::vector<OutlineLoop> transform_selection_outline_;
  QRegion transform_selection_region_;
  qint64 transform_selection_mask_key_{0};
  [[nodiscard]] std::optional<TransformFloatingSelection> reuse_move_float(const Layer& layer, QRect& floating_rect);
  std::vector<LayerId> transform_mask_only_ids_;
  std::vector<LayerId> transform_session_root_ids_;
  // One composited snapshot of only the target subtree (non-target
  // non-adjustment leaves hidden), blitted with the painter transform during
  // drags; approximate like the move proxy, accurate patches at release and
  // numeric edits. Rect is the identity doc-space rect the snapshot covers.
  QImage transform_multi_snapshot_{};
  QRect transform_multi_snapshot_rect_{};
  int transform_multi_snapshot_scale_level_{0};
  // The artboard the targets sit on (all of them), the snapshot blit's clip: the snapshot
  // renders that artboard as a plain group, without paper or clip (docs/artboards.md).
  std::optional<QRect> transform_multi_snapshot_clip_{};
  // Commit-time preview composition (see arm_transform_commit_hold): shown
  // instead of the stale render cache while the commit's refresh is pending.
  // Armed just before the commit's document_changed call (the fresh flag lets
  // that one notification through); any other document change clears it, and
  // paint drops it once the cache settles. May be mip-sized when the session
  // base came from the preview-scaled document.
  QImage transform_commit_hold_image_{};
  int transform_commit_hold_scale_level_{0};
  bool transform_commit_hold_fresh_{false};
  bool warping_layer_{false};
  bool dragging_warp_handle_{false};
  bool warp_style_dragging_{false};  // the options bar's Bend slider is held
  TransformSessionStep warp_style_step_at_press_{};
  int warp_drag_index_{-1};
  std::optional<LayerId> warp_layer_id_;
  WarpMeshGrid warp_mesh_{};           // 4x4 working cage, content space
  WarpMeshGrid warp_original_mesh_{};  // for the no-change check on commit
  std::array<double, 9> warp_content_to_document_{1.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0};
  std::array<double, 9> warp_document_to_content_{1.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0};
  double warp_content_width_{0.0};
  double warp_content_height_{0.0};
  bool warp_target_smart_object_{false};
  QString warp_style_{QStringLiteral("warpCustom")};
  double warp_style_value_{0.0};
  QImage warp_source_image_{};
  QImage warp_base_cache_{};
  // Level the warp base was composited at (preview-scaled document); 0 = full-res.
  int warp_base_cache_scale_level_{0};
  std::vector<QImage> warp_base_display_mip_cache_{};
  qint64 warp_base_display_mip_source_key_{0};
  // Bounded patches of the warped layer over its effect rect, drawn above the
  // (layer-hidden) base cache.
  std::vector<RenderedDocumentPatch> warp_preview_patches_{};
  // Composite level the patches rendered at (their images are that mip of their
  // full-res document_rect; 0 = full-res), and the full-res document area they are
  // valid for (outside it the warped layer was not rendered).
  int warp_preview_patches_scale_level_{0};
  QRect warp_preview_covered_rect_{};
  // warp_source_image_ halved once per entry (index 0 = level 1), built on demand.
  std::vector<QImage> warp_source_mips_{};
  bool warp_preview_view_refresh_pending_{false};
  // A handle drag moved the mesh since the last preview render; the next paint
  // renders it once (GitHub #298: rendering per mouse move fell behind fast input).
  bool warp_drag_preview_pending_{false};
  // True when warp_content_to_document_ carries a composed free-transform stage
  // (the single-session toggle), so commit must bake even with an untouched mesh.
  bool warp_entry_changed_{false};
  // Pending warp stashed across a warp -> free-transform mode switch: the affine
  // stage previews over the baked warp, and commit composes its delta into this
  // map for one final bake. Set only by switch_warp_to_free_transform; cleared by
  // the free-transform commit/cancel or by resuming the cage.
  bool transform_has_pending_warp_{false};
  bool pending_warp_changed_{false};
  bool pending_warp_smart_object_{false};
  WarpMeshGrid pending_warp_mesh_{};
  std::vector<TransformSessionStep> transform_session_undo_steps_;
  std::vector<TransformSessionStep> transform_session_redo_steps_;
  TransformSessionStep transform_session_step_at_press_{};
  bool transform_session_last_step_was_nudge_{false};
  WarpMeshGrid pending_warp_original_mesh_{};
  std::array<double, 9> pending_warp_content_to_document_{1.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0};
  double pending_warp_content_width_{0.0};
  double pending_warp_content_height_{0.0};
  QString pending_warp_style_{QStringLiteral("warpCustom")};
  double pending_warp_style_value_{0.0};
  QImage pending_warp_source_image_{};
  std::optional<LayerId> move_transform_controls_layer_id_{};
  std::function<void(QString)> before_edit_callback_;
  std::function<void(QString, std::uint64_t)> edit_run_before_edit_callback_;
  // One held arrow key's layer nudges (first press plus its auto-repeats) share a run
  // token, so they fold into one undo step (GitHub #659). 0 when no hold is running.
  int layer_nudge_hold_key_{0};
  std::uint64_t layer_nudge_hold_token_{0};
  std::function<void(const PaintStrokeHistoryEvent&)> paint_stroke_history_callback_;
  // Set between arm_paint_stroke_history and finish_paint_stroke_history;
  // active_edit_target_changed_impl unions every reported region into the rect.
  bool paint_stroke_history_armed_{false};
  PaintStrokeHistoryEvent paint_stroke_history_event_{};
  std::optional<QRect> brush_gradient_bounds_;
  // The groups around the layer a stroke paints on (and that layer, when it is a group whose
  // mask is painted), each with the style-mask revision of the state the canvas last
  // rendered: the press, then every patch of the stroke. A dab changes a group's flattened
  // children under the dab only, so the next patch hands these to the render as bases
  // (StrokePatchWindows::GroupBase) and the group's silhouette is patched, not flattened
  // again. `own` marks a base one of the stroke's patches made: no undo state has it, so the
  // next patch may take it out of the cache. Anything but a further dab on the same layer
  // clears the list (cancel_brush_realign_job's callers), and the next patch then flattens
  // the whole group once.
  struct BrushGroupBase {
    LayerId group{0};
    std::uint64_t revision{0};
    bool own{false};
  };
  std::vector<BrushGroupBase> brush_group_bases_;
  LayerId brush_group_bases_layer_{0};
  void capture_brush_group_bases(bool own);
  [[nodiscard]] bool active_mask_is_feathered() const;
  // The painting tool's theme id while a stroke's "stroke-start" awaits its "stroke-end".
  QString theme_stroke_tool_;
  std::optional<patchy::LayerGrowthReserve> stroke_growth_reserve_{};
  std::function<void(QString, SelectionSnapshot, bool)> selection_history_callback_;
  std::function<void()> quick_mask_changed_callback_;
  std::function<bool(LayerId, QString, PixelBuffer, QRegion)> smart_filter_mask_committed_callback_;
  std::function<void(SelectionMode)> selection_mode_changed_callback_;
  std::function<void(QColor)> color_picked_callback_;
  std::function<void(QColor)> background_color_picked_callback_;
  std::function<void(const PickedSample&)> sample_picked_callback_;
  std::function<void()> color_pick_finished_callback_;
  // The Eyedropper tool's own Alt+click picks the background color; the paint
  // tools' temporary Alt eyedropper always picks the foreground (issue 150).
  bool color_pick_to_background_{false};
  // One "no layer to sample" warning per pick gesture, not one per drag step.
  bool color_pick_layer_warned_{false};
  // Set once a pick gesture has reported a color: later drag steps that sample the same
  // color skip the callbacks (color panels, status bar; GitHub #478).
  bool color_pick_reported_{false};
  // The alpha that report carried: the same color with another alpha is a new sample.
  std::optional<int> color_pick_reported_alpha_{};
  std::function<void(const CanvasReadGesture&)> transient_read_callback_;
  QCursor transient_read_cursor_{Qt::CrossCursor};
  bool transient_read_dragging_{false};
  std::optional<CurvesClippingMode> curves_clipping_mode_{};
  std::optional<CurvesChannel> curves_clipping_channel_{};
  QImage curves_clipping_preview_image_{};
  std::vector<QImage> curves_clipping_display_mip_cache_{};
  qint64 curves_clipping_display_mip_source_key_{0};
  // Proofed copies of the images the paint path draws, by QImage::cacheKey, least recently
  // used first. Bounded in count and bytes; a miss costs one pass over that image.
  struct ProofedImage {
    qint64 source_key{0};
    QImage image;
  };
  std::shared_ptr<const CmykProofTransform> proof_display_transform_;
  std::vector<ProofedImage> proofed_images_;
  std::function<void()> brush_settings_changed_callback_;
  std::function<void(PenButtonAction)> pen_button_action_callback_;
  std::function<void(QPoint, QRect)> text_requested_callback_;
  std::optional<QPointF> text_request_precise_point_;
  // Calls the text-requested callback for a press at widget_position on existing text, with
  // text_request_precise_point set for the length of the call.
  void request_text_at_press(QPoint document_point, QPointF widget_position);
  std::function<bool(QPointF, bool)> text_entry_selection_drag_callback_;
  std::function<void(LayerId)> active_layer_changed_callback_;
  std::function<void(int)> layer_opacity_digit_callback_;
  std::function<void()> airbrush_flow_digit_callback_;
  std::function<void(std::vector<LayerId>, LayerId)> layer_selection_requested_callback_;
  std::function<bool(std::vector<LayerId>, std::uint64_t)> move_duplicate_requested_callback_;
  std::function<void(QString)> status_callback_;
  std::function<QList<QAction*>()> selection_context_actions_callback_;
  std::function<QList<QAction*>()> selection_tool_context_actions_callback_;
  std::function<QList<QAction*>()> zoom_tool_context_actions_callback_;
  std::function<QList<QAction*>()> transform_session_context_actions_callback_;
  std::function<QList<QAction*>()> crop_context_actions_callback_;
  std::function<QList<QAction*>()> screen_mode_context_actions_callback_;
  std::function<void(CanvasBrushPanel&, CanvasTool)> brush_context_rows_callback_;
  std::function<bool()> unused_escape_callback_;
  std::function<bool(int)> brush_rotate_callback_;
  std::function<QList<QAction*>()> shape_context_actions_callback_;
  std::function<QList<QAction*>()> layer_context_actions_callback_;
  std::function<QList<QAction*>()> layer_commands_context_actions_callback_;
  std::function<QList<PathContextEntry>()> path_context_actions_callback_;
  bool vector_preview_enabled_{false};
  std::optional<std::pair<LayerId, QTransform>> vector_preview_transform_key_;
  // The transform scene's document, kept for the pixel grid's tones: the render cache still
  // holds the layer where it was, so the grid over the frame samples this document instead
  // (a composite of the view's document rect only, made on the preview worker).
  std::shared_ptr<const Document> vector_preview_transform_document_;
  QImage vector_preview_grid_image_;
  QRect vector_preview_grid_rect_;
  // Set by paintEvent when the sharp frame covered a Free Transform session's content, so
  // draw_free_transform draws only the box, not the resampled pixels over the frame.
  bool transform_vector_preview_drawn_{false};
  std::uint64_t vector_preview_generation_{1};
  std::uint64_t vector_preview_completed_generation_{0};
  std::shared_ptr<const VectorPreviewScene> vector_preview_scene_;
  std::shared_ptr<std::atomic_bool> vector_preview_cancel_;
  bool vector_preview_in_flight_{false};
  std::optional<VectorPreviewView> vector_preview_requested_view_;
  std::optional<VectorPreviewView> vector_preview_completed_view_;
  VectorPreviewFallback vector_preview_fallback_{VectorPreviewFallback::None};
  QImage vector_preview_image_;
  QString vector_preview_status_;
  std::function<void(QString, bool)> vector_preview_status_callback_;
  std::function<void(QString)> error_status_callback_;
  std::function<void(CanvasInfoState)> info_callback_;
  std::function<void()> document_changed_callback_;
  std::function<void(DocumentChangeReason)> document_changed_reason_callback_;
  std::function<void()> view_changed_callback_;
  std::function<void()> transform_controls_changed_callback_;
  std::function<bool(LayerId)> text_layer_transform_render_callback_;
  std::function<bool(const std::vector<LayerId>&)> missing_font_transform_confirm_callback_;
  std::function<bool(LayerId)> smart_object_transform_render_callback_;
  std::function<bool(LayerId, const QTransform&)> upright_layer_render_callback_;
  std::function<std::optional<QImage>(LayerId, QString*)> smart_object_source_image_callback_;
  std::function<void(LayerId)> smart_object_paint_prompt_callback_;
};

// `TransformedImage` (the result type) lives in ui/canvas_types.hpp so the smart-object
// renderer's header needs no CanvasWidget. Resamples `source` through `source_to_document`
// into document space (straight-alpha RGBA8888; samples are premultiplied-weighted so
// transparent texels never bleed color). Shared by the free-transform commit path and the
// smart-object preview renderer.
TransformedImage resample_transformed_rgba8(const QImage& source, const QTransform& source_to_document,
                                            CanvasWidget::TransformInterpolation interpolation);
// Warp-mesh variant: inverts each cell of the forward-evaluated surface grid
// (core/warp_mesh) per output pixel; folds resolve first-writer-wins in row-major
// cell order (deterministic simplification). Output rows split across workers,
// byte-identical to the sequential walk. `clip` (grid document space) limits the
// output to that rect; the kept pixels equal the unclipped render's.
TransformedImage resample_warped_rgba8(const QImage& source, const WarpSurfaceGrid& grid,
                                       CanvasWidget::TransformInterpolation interpolation,
                                       const std::optional<Rect>& clip = std::nullopt);
// Gray8 variant for linked layer masks (multi-target Free Transform commit):
// samples outside the source read as `default_color`, never 0, so a transformed
// mask blends toward its implicit surround instead of growing a fringe at the
// new bounds edge.
struct TransformedMask {
  PixelBuffer pixels;
  Rect bounds{};
};
TransformedMask resample_transformed_gray8(const PixelBuffer& source, std::uint8_t default_color,
                                           const QTransform& source_to_document,
                                           CanvasWidget::TransformInterpolation interpolation);

}  // namespace patchy::ui
