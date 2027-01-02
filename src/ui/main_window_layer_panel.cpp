// MainWindow's layer-panel implementation, split out of main_window.cpp:
// layer-list row construction and thumbnails, panel/document-info refresh,
// and the layer-list drag/visibility plumbing. Pure function moves from
// main_window.cpp; behavior must stay identical.

#include "ai/segmentation_engine.hpp"
#include "core/artboard.hpp"
#include "core/layer.hpp"
#include "core/pixel_buffer.hpp"
#include "core/pixel_tools.hpp"
#include "core/rect_utils.hpp"
#include "core/vector_shape.hpp"
#include "core/adjustment_layer.hpp"
#include "core/smart_filter.hpp"
#include "core/smart_filter_schema.hpp"
#include "ui/document_path_label.hpp"
#include "ui/canvas_types.hpp"
#include "color/color_management.hpp"
#include "core/palette.hpp"
#include "ui/main_window.hpp"
#include "ui/transparency_checkerboard.hpp"
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QLayout>
#include <QMimeData>
#include <QResizeEvent>
#include <QPushButton>
#include <QScrollBar>
#include <QStatusBar>
#include "ui/canvas_widget.hpp"
#include "ui/main_window_shared.hpp"
#include "ui/script_engine.hpp"

#include "core/layer_metadata.hpp"
#include "psd/psd_document_io.hpp"
#include "core/smart_object.hpp"
#include "core/layer_render_utils.hpp"
#include "ui/canvas_widget_shared.hpp"
#include "core/layer_tree.hpp"
#include "core/pixel_depth.hpp"
#include "ui/action_icons.hpp"
#include "ui/blend_mode_ui.hpp"
#include "ui/edit_conversions.hpp"
#include "ui/brush_dynamics_popup.hpp"
#include "ui/brush_tip_manager_dialog.hpp"
#include "ui/click_modifier_recorder.hpp"
#include "ui/modifier_names.hpp"
#include "ui/filter_workflows.hpp"
#include "ui/localization.hpp"
#include "ui/dialog_utils.hpp"
#include "ui/document_float_window.hpp"
#include "ui/color_panel.hpp"
#include "ui/layer_style_dialog.hpp"
#include "ui/layer_list_widget.hpp"
#include "ui/layer_menu_icons.hpp"
#include "ui/layer_thumbnail_size.hpp"
#include "ui/measurement_units.hpp"
#include "ui/opacity_spin_box.hpp"
#include "ui/paths_panel.hpp"
#include "ui/scanner_import.hpp"
#include "ui/smart_filter_table_ui.hpp"
#include "ui/text_font_service.hpp"
#include "ui/tile_preview_window.hpp"
#include "ui/ui_profile.hpp"
#include "ui/warp_text_dialog.hpp"
#include "ui/qt_geometry.hpp"
#include "ui/update_checker.hpp"
#include "ui/status_document_info.hpp"
#include "ui/zoom_status_bar.hpp"
#include "ui/theme_palette.hpp"
#include "ui/theme_qss.hpp"

#include <QAbstractItemView>
#include <QAction>
#include <QBrush>
#include <QColor>
#include <QCoreApplication>
#include <QDropEvent>
#include <QEvent>
#include <QHBoxLayout>
#include <QImage>
#include <QItemSelection>
#include <QItemSelectionModel>
#include <QLabel>
#include <QLatin1Char>
#include <QLinearGradient>
#include <QListWidget>
#include <QListWidgetItem>
#include <QLocale>
#include <QMenu>
#include <QMouseEvent>
#include <QObject>
#include <QPaintEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QPixmap>
#include <QPoint>
#include <QPointF>
#include <QPointer>
#include <QPolygonF>
#include <QRect>
#include <QRectF>
#include <QRgb>
#include <QScopeGuard>
#include <QSignalBlocker>
#include <QSize>
#include <QSizePolicy>
#include <QString>
#include <QStringList>
#include <QStringLiteral>
#include <QStyle>
#include <QStyleOption>
#include <QStylePainter>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QVariant>
#include <QWidget>
#include <Qt>
#include <QtGlobal>

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cmath>
#include <numbers>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <iterator>
#include <memory>
#include <optional>
#include <ratio>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>


// Icon resources live in the static patchy_ui library; force registration before first use.
int qInitResources_icons();

namespace patchy::ui {

namespace {

// " (Angle 50 degrees, Mode Normal)" for a table-described Smart Filter row
// tooltip; empty for a filter without visible settings.
QString smart_filter_schema_summary(const SmartFilterSchema& schema,
                                    const SchemaSmartFilter& settings) {
  QStringList parts;
  for (std::size_t index = 0; index < schema.fields.size() && index < settings.values.size();
       ++index) {
    const auto& field = schema.fields[index];
    if (field.hidden) {
      continue;
    }
    const auto value = settings.values[index];
    QString text;
    switch (field.type) {
      case SmartFilterFieldType::Integer:
        text = QString::number(value) +
               (field.suffix != nullptr ? translate_data_text(field.suffix) : QString());
        break;
      case SmartFilterFieldType::PointList:
        break;
      case SmartFilterFieldType::Boolean:
        text = value != 0 ? QObject::tr("On") : QObject::tr("Off");
        break;
      case SmartFilterFieldType::Enum:
        if (value >= 0 && static_cast<std::size_t>(value) < field.options.size()) {
          text = translate_data_text(field.options[static_cast<std::size_t>(value)].label);
        }
        break;
    }
    parts.push_back(QObject::tr("%1 %2").arg(translate_data_text(field.label), text));
  }
  return parts.isEmpty() ? QString() : QStringLiteral(" (") + parts.join(QStringLiteral(", ")) +
                                           QLatin1Char(')');
}

constexpr const char* kLayerContentThumbnailRevisionProperty = "patchyContentRevision";
// Set while the thumbnail leaves out a text layer's missing-font badge because an open session
// already draws the layer in installed faces (GitHub issue 178).
constexpr const char* kLayerContentThumbnailFontBadgeHiddenProperty = "patchyFontBadgeHidden";
constexpr const char* kLayerMaskThumbnailRevisionProperty = "patchyMaskRevision";

constexpr int kLayerRowBaseIndent = 6;
// The color label strip sits inside the base indent (GitHub issue 244).
constexpr int kLayerColorStripWidth = 4;
static_assert(kLayerColorStripWidth < kLayerRowBaseIndent);
// The folder, Layer Styles and Smart Filters arrows (#386 follow-up: smaller than the old
// 18 px). The QSS sets the same content width; its 1 px border on each side makes the slot.
constexpr int kLayerFolderDisclosureWidth = 10;
constexpr int kLayerFolderDisclosureHeight = 20;
constexpr int kLayerDisclosureSlotWidth = kLayerFolderDisclosureWidth + 2;
// The row keeps the eye, folder arrow, clip badge and thumbnail close (#397): one small gap.
constexpr int kLayerRowHorizontalSpacing = 4;
// One nesting level: a child's thumbnail (and every column after it) sits this far right of
// its folder's (#386 follow-up).
constexpr int kLayerChildIndent = 16;

// Column layout (#386 follow-up): in a document with any folder every main row reserves the
// arrow slot, so content thumbnails form one column per depth whether or not a row has an
// arrow. A folder row's indent is followed by the row spacing and its arrow; any other row's
// indent takes the arrow slot itself. A document without folders reserves nothing (#397).
int layer_tree_indent_width(int depth, bool takes_arrow_slot) {
  if (takes_arrow_slot) {
    return std::max(0, depth) * kLayerChildIndent + kLayerDisclosureSlotWidth;
  }
  return depth > 0 ? depth * kLayerChildIndent - kLayerRowHorizontalSpacing : 0;
}

// Every row reserves the folder-arrow slot once the document has a folder, so thumbnails line
// up per depth (#386 follow-up). A nested folder needs a top-level one, so the top level decides.
bool layer_list_needs_arrow_column(const Document& document) {
  return std::any_of(document.layers().begin(), document.layers().end(),
                     [](const Layer& layer) { return layer.kind() == LayerKind::Group; });
}

// What a disclosure-arrow click toggles: the folder alone, the folder and its
// nested folders (Alt), or every folder in the document (Ctrl+Alt, Photoshop's
// binding).
enum class LayerFolderToggleScope { Single, Branch, All };

class LayerTreeIndentWidget final : public QWidget {
public:
  LayerTreeIndentWidget(int depth, bool takes_arrow_slot, QWidget* parent = nullptr)
      : QWidget(parent), depth_(std::max(0, depth)) {
    setObjectName(QStringLiteral("layerTreeIndent"));
    setFixedWidth(layer_tree_indent_width(depth_, takes_arrow_slot));
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
    setAttribute(Qt::WA_TransparentForMouseEvents);
  }

protected:
  void paintEvent(QPaintEvent* event) override {
    QWidget::paintEvent(event);
    if (depth_ <= 0) {
      return;
    }

    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, false);
    auto depth_guide = theme().layer_depth_guide;
    depth_guide.setAlpha(125);
    painter.setPen(QPen(depth_guide, 1));
    // Each guide runs under that level's folder arrow.
    for (int level = 0; level < depth_; ++level) {
      const auto x = level * kLayerChildIndent + kLayerDisclosureSlotWidth / 2;
      painter.drawLine(QPoint(x, 4), QPoint(x, height() - 4));
    }
  }

private:
  int depth_{0};
};

class LayerRowElidingLabel final : public QLabel {
public:
  explicit LayerRowElidingLabel(const QString& text, QWidget* parent = nullptr) : QLabel(text, parent) {
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    setMinimumWidth(fontMetrics().horizontalAdvance(QStringLiteral("…")));
  }

protected:
  void paintEvent(QPaintEvent* /*event*/) override {
    QPainter painter(this);
    drawFrame(&painter);

    auto text_rect = contentsRect();
    const auto label_margin = margin();
    text_rect.adjust(label_margin, label_margin, -label_margin, -label_margin);
    if (text_rect.isEmpty()) {
      return;
    }

    QStyleOption option;
    option.initFrom(this);
    painter.setFont(font());
    const auto flags = QStyle::visualAlignment(layoutDirection(), alignment()) | Qt::TextSingleLine;
    const auto visible_text =
        painter.fontMetrics().elidedText(text(), Qt::ElideRight, text_rect.width(), Qt::TextSingleLine);
    style()->drawItemText(&painter, text_rect, flags, option.palette,
                          option.state.testFlag(QStyle::State_Enabled), visible_text, foregroundRole());
  }
};

// A row badge (fx, smart object, vector shape) stays clickable on a hidden layer
// (GitHub issue 230): it opens the same editor, so only its look follows the
// row's dimming. With kLayerRowBadgeDimmedProperty set it paints its icon in the
// disabled mode, the grayed art a disabled badge showed before. The pixmap is
// taken at paint time, so a scheme change still repaints it. QSS cannot dim an
// icon, so the paint path reads the property itself.
constexpr char kLayerRowBadgeDimmedProperty[] = "layerRowBadgeDimmed";

// Style-sheet polish writes its min-width and min-height into a row button's minimum size,
// replacing what setFixedSize set: the generic QToolButton minimum made the badges 28 px wide
// and tall (the vector badge 34 px square), and the "min-width: 0" that undoes it left a 2 px
// minimum, so a crowded row squashed the buttons (the #494 follow-up). Each polish and style
// change puts the fixed size back.
void restore_layer_row_button_size(QToolButton& button, const QEvent* event, QSize size) {
  if (event->type() == QEvent::Polish || event->type() == QEvent::StyleChange) {
    button.setMinimumSize(size);
    button.setMaximumSize(size);
  }
}

class LayerRowBadgeButton final : public QToolButton {
public:
  static constexpr int kSide = 20;

  explicit LayerRowBadgeButton(QWidget* parent) : QToolButton(parent) {
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
  }
  [[nodiscard]] QSize sizeHint() const override { return {kSide, kSide}; }
  [[nodiscard]] QSize minimumSizeHint() const override { return {kSide, kSide}; }

protected:
  bool event(QEvent* event) override {
    const bool handled = QToolButton::event(event);
    restore_layer_row_button_size(*this, event, QSize(kSide, kSide));
    return handled;
  }

protected:
  void paintEvent(QPaintEvent* /*event*/) override {
    QStylePainter painter(this);
    QStyleOptionToolButton option;
    initStyleOption(&option);
    if (property(kLayerRowBadgeDimmedProperty).toBool() && !option.icon.isNull()) {
      option.icon = QIcon(option.icon.pixmap(option.iconSize, devicePixelRatioF(), QIcon::Disabled));
    }
    painter.drawComplexControl(QStyle::CC_ToolButton, option);
  }
};

// A row button narrower than the generic QToolButton minimum: the clipping badge (#397), as
// wide as the content thumbnail so it centers on the base row's thumbnail, and the mask link.
// The size lives in the hints and is put back after each polish (restore_layer_row_button_size).
class LayerRowFixedSizeButton final : public QToolButton {
public:
  LayerRowFixedSizeButton(QSize size, QWidget* parent) : QToolButton(parent), size_(size) {
    setFixedSize(size);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
  }
  [[nodiscard]] QSize sizeHint() const override { return size_; }
  [[nodiscard]] QSize minimumSizeHint() const override { return size_; }

protected:
  bool event(QEvent* event) override {
    const bool handled = QToolButton::event(event);
    restore_layer_row_button_size(*this, event, size_);
    return handled;
  }

private:
  QSize size_;
};

// A folder arrow's look and tooltip for an open or a closed folder.
void show_folder_disclosure_state(QToolButton& disclosure, bool expanded) {
  disclosure.setChecked(expanded);
  disclosure.setArrowType(expanded ? Qt::DownArrow : Qt::RightArrow);
  disclosure.setToolTip(
      expanded ? resolve_modifier_names(QObject::tr(
                     "Collapse folder (%ALT%-click includes nested folders, %CTRL%+%ALT%-click all folders)"))
               : resolve_modifier_names(QObject::tr(
                     "Expand folder (%ALT%-click includes nested folders, %CTRL%+%ALT%-click all folders)")));
}

// The eye's in-place update (set_layer_visibility) dims or restores a row's badges
// without rebuilding the row.
void set_layer_row_badges_dimmed(QWidget* row, bool dimmed) {
  // dynamic_cast, not findChildren<LayerRowBadgeButton*>: the class has no Q_OBJECT.
  for (auto* button : row->findChildren<QToolButton*>()) {
    auto* badge = dynamic_cast<LayerRowBadgeButton*>(button);
    if (badge != nullptr && badge->property(kLayerRowBadgeDimmedProperty).toBool() != dimmed) {
      badge->setProperty(kLayerRowBadgeDimmedProperty, dimmed);
      badge->update();
    }
  }
}

QString layer_visibility_tooltip(bool visible) {
  // Alt-click isolates the layer (GitHub issue 549; MainWindow::isolate_layer_visibility).
  return resolve_modifier_names(
      visible ? QObject::tr("Layer visible. Click to hide. %ALT%-click to show only this layer.")
              : QObject::tr("Layer hidden. Click to show. %ALT%-click to show only this layer."));
}

// A row inside a hidden folder (local-085): its eye keeps its own state and still toggles, but
// nothing of the layer can show, so the eye says so. `kLayerEyeDimmedProperty` marks it and
// the other two name the nearest hidden folder for the tooltip.
constexpr char kLayerEyeDimmedProperty[] = "layerEyeDimmed";
constexpr char kLayerEyeHiddenFolderProperty[] = "layerEyeHiddenFolder";
constexpr char kLayerEyeHiddenFolderIsArtboardProperty[] = "layerEyeHiddenFolderIsArtboard";

void update_layer_visibility_button(QToolButton* button, bool visible) {
  if (button == nullptr) {
    return;
  }
  // Dimmed, both states take the hidden eye's tint: the open almond then reads "on, but not
  // showing", and the closed lid stays what it is. layer_eye_off is the one eye color every
  // palette keeps visible on a plain and on a selected row.
  const bool dimmed = button->property(kLayerEyeDimmedProperty).toBool();
  button->setText(QString());
  button->setIcon(simple_icon(visible ? QStringLiteral("eye") : QStringLiteral("eyeOff"),
                              visible && !dimmed ? theme().layer_eye_on : theme().layer_eye_off));
  auto tooltip = layer_visibility_tooltip(visible);
  if (const auto folder = button->property(kLayerEyeHiddenFolderProperty); dimmed && folder.isValid()) {
    tooltip += QLatin1Char('\n');
    tooltip += (button->property(kLayerEyeHiddenFolderIsArtboardProperty).toBool()
                    ? QObject::tr("The artboard \"%1\" is hidden, so this layer does not show.")
                    : QObject::tr("The folder \"%1\" is hidden, so this layer does not show."))
                   .arg(folder.toString());
  }
  button->setToolTip(tooltip);
}

QString layer_lock_flag_tooltip(LayerLockFlags flag, bool inherited) {
  QString text;
  if (flag == kLayerLockTransparentPixels) {
    text = QObject::tr("Transparent pixels locked");
  } else if (flag == kLayerLockImagePixels) {
    text = QObject::tr("Image pixels locked");
  } else if (flag == kLayerLockPosition) {
    text = QObject::tr("Position locked");
  } else if (flag == kLayerLockArtboardAutonest) {
    text = QObject::tr("Auto-nesting into and out of artboards prevented");
  } else {
    text = QObject::tr("Layer locked");
  }
  return inherited ? QObject::tr("%1 by folder").arg(text) : text;
}

// The layer_lock_icon kind for one lock (GitHub issue 484).
QString layer_lock_flag_icon_key(LayerLockFlags flag) {
  if (flag == kLayerLockTransparentPixels) {
    return QStringLiteral("transparent");
  }
  if (flag == kLayerLockImagePixels) {
    return QStringLiteral("pixels");
  }
  if (flag == kLayerLockPosition) {
    return QStringLiteral("position");
  }
  if (flag == kLayerLockArtboardAutonest) {
    return QStringLiteral("autonest");
  }
  return QStringLiteral("all");
}

// The Background row's padlock (GitHub #629): a click turns the layer into an ordinary one
// (Layer from Background). It takes the press itself, so the click neither selects the row nor
// starts a drag (LayerListWidget leaves a plain click on it alone: layer_row_button_owns_clicks).
class LayerBackgroundBadge final : public QLabel {
public:
  LayerBackgroundBadge(QWidget* parent, std::function<void()> unlock) : QLabel(parent), unlock_(std::move(unlock)) {}

protected:
  void mousePressEvent(QMouseEvent* event) override {
    if (event->button() == Qt::LeftButton) {
      pressed_ = true;
      event->accept();
      return;
    }
    QLabel::mousePressEvent(event);
  }
  void mouseReleaseEvent(QMouseEvent* event) override {
    if (event->button() != Qt::LeftButton || !pressed_) {
      QLabel::mouseReleaseEvent(event);
      return;
    }
    pressed_ = false;
    event->accept();
    if (unlock_ && rect().contains(event->position().toPoint())) {
      // Deferred: the command rebuilds the layer rows, deleting this badge.
      QTimer::singleShot(0, window(), unlock_);
    }
  }
  void mouseDoubleClickEvent(QMouseEvent* event) override { event->accept(); }

private:
  std::function<void()> unlock_;
  bool pressed_ = false;
};

QLabel* make_layer_lock_badge(LayerLockFlags flag, bool inherited, QWidget* parent, LayerListWidget* list_parent,
                              std::function<void()> unlock_background = {}) {
  auto* badge = unlock_background ? new LayerBackgroundBadge(parent, std::move(unlock_background)) : new QLabel(parent);
  badge->setObjectName(QStringLiteral("layerLockBadge"));
  badge->setFixedSize(18, 18);
  badge->setAlignment(Qt::AlignCenter);
  badge->setToolTip(layer_lock_flag_tooltip(flag, inherited));
  badge->setProperty("inherited", inherited);
  const auto role = inherited ? &ThemePalette::layer_lock_badge_inherited : &ThemePalette::layer_lock_badge_active;
  // Rendered at the screen's pixel ratio so the badge stays sharp on HiDPI.
  const auto ratio = parent != nullptr ? parent->devicePixelRatioF() : qApp->devicePixelRatio();
  badge->setPixmap(layer_lock_icon(layer_lock_flag_icon_key(flag), role).pixmap(QSize(14, 14), ratio));
  if (list_parent != nullptr) {
    badge->installEventFilter(list_parent);
  }
  return badge;
}

// The theme role that paints a color label (GitHub issues 244, 635); none for kLayerColorNone.
QColor ThemePalette::* layer_color_label_role(LayerColorLabel label) {
  switch (label) {
    case kLayerColorRed:
      return &ThemePalette::layer_color_red;
    case kLayerColorOrange:
      return &ThemePalette::layer_color_orange;
    case kLayerColorYellow:
      return &ThemePalette::layer_color_yellow;
    case kLayerColorGreen:
      return &ThemePalette::layer_color_green;
    case kLayerColorBlue:
      return &ThemePalette::layer_color_blue;
    case kLayerColorViolet:
      return &ThemePalette::layer_color_violet;
    case kLayerColorGray:
      return &ThemePalette::layer_color_gray;
    case kLayerColorSeafoam:
      return &ThemePalette::layer_color_seafoam;
    case kLayerColorIndigo:
      return &ThemePalette::layer_color_indigo;
    case kLayerColorMagenta:
      return &ThemePalette::layer_color_magenta;
    case kLayerColorFuchsia:
      return &ThemePalette::layer_color_fuchsia;
    default:
      return nullptr;
  }
}

// Row color "Whole row" (GitHub issue 680): the label's theme color laid thinly over the whole
// row, under its controls, so text stays readable in Dark and Light. A selected row shows the
// selection color alone (the 4 px strip still names the label), so selection stays plain. The
// color is read from theme() when painted, so a scheme change recolors it.
class LayerRowColorTint final : public QWidget {
public:
  // About 22 percent of the label color over the row background.
  static constexpr int kAlpha = 56;

  LayerRowColorTint(QWidget* row, LayerColorLabel label) : QWidget(row), label_(label) {
    setObjectName(QStringLiteral("layerRowColorTint"));
    setAttribute(Qt::WA_TransparentForMouseEvents, true);
    setFocusPolicy(Qt::NoFocus);
    setGeometry(row->rect());
    lower();
    row->installEventFilter(this);
  }

protected:
  bool eventFilter(QObject* watched, QEvent* event) override {
    if (watched == parentWidget() && event->type() == QEvent::Resize) {
      setGeometry(parentWidget()->rect());
      lower();
    }
    return QWidget::eventFilter(watched, event);
  }

  void paintEvent(QPaintEvent*) override {
    const auto role = layer_color_label_role(label_);
    if (role == nullptr || parentWidget() == nullptr || parentWidget()->property("layerRowSelected").toBool()) {
      return;
    }
    auto color = theme().*role;
    color.setAlpha(kAlpha);
    QPainter painter(this);
    // The row's bottom border stays the theme's.
    painter.fillRect(rect().adjusted(0, 0, 0, -1), color);
  }

private:
  LayerColorLabel label_;
};

// The row's lock badges, one per lock while they fit; a row out of room (every badge at once
// in a narrow panel, the #494 follow-up) folds them into one padlock whose tooltip lists the
// locks. The strip's minimum is the folded padlock, so the list sizes rows to fit folded
// (LayerListWidget::refresh_row_widths); it unfolds whenever the main row has room for every
// badge beside the name's minimum. Children are placed by hand: a layout would tie the hints
// to what is shown.
class LayerRowLockStrip final : public QWidget {
public:
  explicit LayerRowLockStrip(QWidget* main_row) : QWidget(main_row) {
    setObjectName(QStringLiteral("layerLockStrip"));
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    main_row->installEventFilter(this);
  }

  void add_badge(QLabel* badge) {
    badge->setParent(this);
    badges_.push_back(badge);
    updateGeometry();
  }

  // Shown instead of the badges when they do not fit; only rows with two or more locks get one.
  void set_summary(QLabel* summary) {
    summary_ = summary;
    summary_->setParent(this);
    summary_->setObjectName(QStringLiteral("layerLockSummaryBadge"));
    summary_->hide();
    updateGeometry();
  }

  [[nodiscard]] bool empty() const noexcept { return badges_.empty(); }

  [[nodiscard]] QSize sizeHint() const override {
    return {folded_ ? kBadge : unfolded_width(), kBadge};
  }
  [[nodiscard]] QSize minimumSizeHint() const override {
    return {summary_ != nullptr ? kBadge : unfolded_width(), kBadge};
  }

protected:
  bool eventFilter(QObject* watched, QEvent* event) override {
    if (watched == parentWidget() && event->type() == QEvent::Resize) {
      update_folding();
    }
    return QWidget::eventFilter(watched, event);
  }

  void resizeEvent(QResizeEvent* event) override {
    QWidget::resizeEvent(event);
    place_badges();
  }

private:
  [[nodiscard]] int unfolded_width() const {
    const auto count = static_cast<int>(badges_.size());
    return count == 0 ? 0 : count * kBadge + (count - 1) * kGap;
  }

  void update_folding() {
    auto* row_layout = parentWidget() != nullptr ? parentWidget()->layout() : nullptr;
    if (summary_ == nullptr || row_layout == nullptr) {
      return;
    }
    // The row's minimum already counts this strip folded.
    const int unfolded_need = row_layout->minimumSize().width() - kBadge + unfolded_width();
    const bool folded = parentWidget()->width() < unfolded_need;
    if (folded != folded_) {
      folded_ = folded;
      updateGeometry();
      place_badges();
    }
  }

  void place_badges() {
    const int top = (height() - kBadge) / 2;
    int left = 0;
    for (auto* badge : badges_) {
      badge->setGeometry(left, top, kBadge, kBadge);
      badge->setVisible(!folded_);
      left += kBadge + kGap;
    }
    if (summary_ != nullptr) {
      summary_->setGeometry(width() - kBadge, top, kBadge, kBadge);
      summary_->setVisible(folded_);
    }
  }

  static constexpr int kBadge = 18;
  static constexpr int kGap = 2;
  std::vector<QLabel*> badges_;
  QLabel* summary_{nullptr};
  bool folded_{false};
};

void set_layer_lock_control_state(QToolButton* button, bool checked, bool mixed, const QString& tooltip) {
  if (button == nullptr) {
    return;
  }
  QSignalBlocker blocker(button);
  button->setChecked(checked);
  button->setProperty("mixed", mixed);
  button->setToolTip(mixed ? QObject::tr("%1\nMixed selection").arg(tooltip) : tooltip);
  button->style()->unpolish(button);
  button->style()->polish(button);
}

void set_property_label_text(QLabel* label, const QString& text) {
  if (label == nullptr) {
    return;
  }
  label->setText(text);
  label->setVisible(!text.trimmed().isEmpty());
}

// Photoshop shapes a thumbnail like its source instead of padding a square
// slot: the larger dimension spans the tile, the other keeps the source aspect
// (never below 1px). Padding a square would wrap an opaque wide layer in
// checkerboard, which reads as transparency that is not there.
QSize thumbnail_tile_size(int source_width, int source_height, int tile_size) {
  if (source_width <= 0 || source_height <= 0) {
    return QSize(tile_size, tile_size);
  }
  const int larger = std::max(source_width, source_height);
  return QSize(std::max(1, (source_width * tile_size + larger / 2) / larger),
               std::max(1, (source_height * tile_size + larger / 2) / larger));
}

// The shape a layer previews itself with: its pixel buffer when it has one,
// its declared bounds otherwise.
QSize layer_preview_source_size(const Layer& layer) {
  const auto& pixels = layer.pixels();
  if (!pixels.empty()) {
    return QSize(pixels.width(), pixels.height());
  }
  return QSize(layer.bounds().width, layer.bounds().height);
}

// Photoshop previews a layer inside the whole document rect, so a thumbnail
// says where the layer's pixels sit, not only what they are: a small layer
// keeps its position and the checkerboard around it, and anything pushed off
// the canvas is clipped away. This maps a tile pixel back to a coordinate in
// the source buffer. Without a document (a preview built before a size is
// known) it degrades to stretching the buffer across the tile.
struct ThumbnailPreviewSpace {
  QSize space;
  QPoint origin;

  [[nodiscard]] int source_x(int x, int tile_width) const {
    return static_cast<int>((static_cast<double>(x) / tile_width) * space.width()) - origin.x();
  }
  [[nodiscard]] int source_y(int y, int tile_height) const {
    return static_cast<int>((static_cast<double>(y) / tile_height) * space.height()) - origin.y();
  }
};

ThumbnailPreviewSpace thumbnail_preview_space(int document_width, int document_height, Rect bounds,
                                              QSize fallback_source,
                                              const std::optional<Rect>& crop = std::nullopt) {
  if (document_width > 0 && document_height > 0) {
    if (crop.has_value() && !crop->empty()) {
      // Zoomed mode (the zoom-thumbnails-to-content preference): the tile is
      // the crop rect instead of the document, so the content fills the
      // preview; the origin re-bases the sampling into the source buffer.
      return {QSize(crop->width, crop->height), QPoint(bounds.x - crop->x, bounds.y - crop->y)};
    }
    return {QSize(document_width, document_height), QPoint(bounds.x, bounds.y)};
  }
  return {fallback_source, QPoint(0, 0)};
}

// Document-space crop for the zoom-thumbnails-to-content preference: the
// layer's visible-alpha extent (revision-cached in core, so painted canvas-
// sized buffers zoom to their strokes), else its declared pixel bounds, else
// its raster mask bounds (adjustment rows preview only a mask). Empty means
// keep the document mapping.
std::optional<Rect> layer_thumbnail_content_crop(const Layer& layer) {
  const auto pixel_bounds = layer_pixel_bounds(layer);
  if (const auto visible = layer_visible_alpha_bounds(layer, pixel_bounds);
      visible.has_value() && !visible->empty()) {
    return visible;
  }
  if (!pixel_bounds.empty()) {
    return pixel_bounds;
  }
  if (layer.mask().has_value() && !layer.mask()->bounds.empty()) {
    return layer.mask()->bounds;
  }
  return std::nullopt;
}

// Whether the mask changes at the edge of its stored rect: some sample on a side of
// `visible` that has canvas beyond it differs from the value the mask has out there.
bool raster_mask_ends_at_its_edge(const LayerMask& mask, Rect visible, int document_width, int document_height) {
  if (!is_coverage_buffer(mask.pixels)) {
    return false;
  }
  const auto differs = [&mask](int x, int y) {
    const auto local_x = x - mask.bounds.x;
    const auto local_y = y - mask.bounds.y;
    return local_x >= 0 && local_y >= 0 && local_x < mask.pixels.width() && local_y < mask.pixels.height() &&
           coverage8_at(mask.pixels, local_x, local_y) != mask.default_color;
  };
  const auto right = visible.x + visible.width - 1;
  const auto bottom = visible.y + visible.height - 1;
  for (int y = visible.y; y <= bottom; ++y) {
    if ((visible.x > 0 && differs(visible.x, y)) || (right < document_width - 1 && differs(right, y))) {
      return true;
    }
  }
  for (int x = visible.x; x <= right; ++x) {
    if ((visible.y > 0 && differs(x, visible.y)) || (bottom < document_height - 1 && differs(x, bottom))) {
      return true;
    }
  }
  return false;
}

// With the zoom preference on, a mask preview frames the mask itself, not the layer's
// pixels (#462 follow-up): a raster mask its stored rect inside the canvas. A mask that
// changes at the edge of that rect, as one made from a selection does, gets some of the
// canvas around it (#889): white alone would read as a mask that hides nothing. A vector
// mask keeps the document mapping (vector_mask_thumbnail_crop) for the same reason.
// `content_crop` is the row's crop (empty: the preference is off, so the document mapping
// stays); `tile_size` is the tile's long edge.
std::optional<Rect> raster_mask_thumbnail_crop(const Layer& layer, const std::optional<Rect>& content_crop,
                                               int document_width, int document_height, int tile_size) {
  if (!content_crop.has_value() || !layer.mask().has_value()) {
    return std::nullopt;
  }
  const auto bounds = intersect_rect(layer.mask()->bounds, Rect{0, 0, document_width, document_height});
  if (bounds.empty()) {
    return std::nullopt;
  }
  if (!raster_mask_ends_at_its_edge(*layer.mask(), bounds, document_width, document_height)) {
    return bounds;
  }
  // An eighth of the long side, and never under 2.5 tile pixels: one is the tile's frame.
  const auto longest = static_cast<double>(std::max(bounds.width, bounds.height));
  const auto margin = static_cast<int>(
      std::ceil(std::max(longest / 8.0, 2.5 * longest / static_cast<double>(std::max(6, tile_size) - 5))));
  // What the canvas edge takes from one side goes to the other.
  const auto widen = [margin](std::int32_t& position, std::int32_t& size, int limit) {
    auto low = position - margin;
    auto high = position + size + margin;
    if (low < 0) {
      high -= low;
      low = 0;
    }
    if (high > limit) {
      low = std::max(0, low - (high - limit));
      high = limit;
    }
    position = low;
    size = high - low;
  };
  auto crop = bounds;
  widen(crop.x, crop.width, document_width);
  widen(crop.y, crop.height, document_height);
  return crop;
}

std::optional<Rect> vector_mask_thumbnail_crop() {
  return std::nullopt;
}

// A frame costs a row and a column on each side, so a hairline tile would be
// nothing but border. Below three pixels the content wins.
void draw_thumbnail_frame(QPainter& painter, QSize tile) {
  if (tile.width() < 3 || tile.height() < 3) {
    return;
  }
  painter.setPen(QPen(theme().layer_thumbnail_border, 1));
  painter.drawRect(QRect(0, 0, tile.width() - 1, tile.height() - 1));
}

// The disabled-mask cross keeps its 3px inset on a square tile and shrinks the
// inset on a short one so the X still spans something.
void draw_thumbnail_disabled_cross(QPainter& painter, QSize tile) {
  const int inset_x = std::min(3, std::max(0, (tile.width() - 3) / 2));
  const int inset_y = std::min(3, std::max(0, (tile.height() - 3) / 2));
  const QPoint top_left(inset_x, inset_y);
  const QPoint bottom_right(tile.width() - 1 - inset_x, tile.height() - 1 - inset_y);
  painter.setRenderHint(QPainter::Antialiasing, true);
  painter.setPen(QPen(theme().layer_mask_disabled_cross, 2));
  painter.drawLine(top_left, bottom_right);
  painter.drawLine(QPoint(bottom_right.x(), top_left.y()), QPoint(top_left.x(), bottom_right.y()));
}

QPixmap layer_mask_thumbnail(const Layer& layer, int document_width, int document_height,
                             const std::optional<Rect>& crop = std::nullopt, int tile_size = 28) {
  const auto& mask = *layer.mask();
  // A mask is gray at the document's depth: a 16 or 32-bit one reads through coverage8_at
  // (GitHub issue 540, where a 16-bit PNG's alpha opened as a mask drew a white tile).
  const auto has_pixels = is_coverage_buffer(mask.pixels);
  // `mask.bounds` is document space and the mask reads `default_color` outside
  // it, which is exactly what the fill plus the in-bounds guard below produce.
  const auto preview = thumbnail_preview_space(
      document_width, document_height, mask.bounds,
      has_pixels ? QSize(mask.pixels.width(), mask.pixels.height()) : layer_preview_source_size(layer),
      crop);
  const auto tile = thumbnail_tile_size(preview.space.width(), preview.space.height(), tile_size);
  // Framed with a margin, a mask under one tile pixel wide or high could fall between two
  // samples: its middle then takes the nearest pixel inside the tile's frame.
  const auto hairline_pixel = [&crop](int tile_length, int space, int origin, int size) {
    if (!crop.has_value() || tile_length < 3 || space <= 0 ||
        static_cast<std::int64_t>(size) * tile_length >= space) {
      return -1;
    }
    const auto center = (origin + size / 2.0) / space * tile_length;
    return std::clamp(static_cast<int>(center), 1, tile_length - 2);
  };
  const auto hairline_x =
      hairline_pixel(tile.width(), preview.space.width(), preview.origin.x(), mask.pixels.width());
  const auto hairline_y =
      hairline_pixel(tile.height(), preview.space.height(), preview.origin.y(), mask.pixels.height());
  QImage image(tile.width(), tile.height(), QImage::Format_RGB888);
  image.fill(QColor(mask.default_color, mask.default_color, mask.default_color));
  if (has_pixels) {
    for (int y = 0; y < tile.height(); ++y) {
      const auto source_y = hairline_y < 0    ? preview.source_y(y, tile.height())
                            : y == hairline_y ? mask.pixels.height() / 2
                                              : -1;
      if (source_y < 0 || source_y >= mask.pixels.height()) {
        continue;
      }
      for (int x = 0; x < tile.width(); ++x) {
        const auto source_x = hairline_x < 0    ? preview.source_x(x, tile.width())
                              : x == hairline_x ? mask.pixels.width() / 2
                                                : -1;
        if (source_x < 0 || source_x >= mask.pixels.width()) {
          continue;
        }
        const auto value = coverage8_at(mask.pixels, source_x, source_y);
        image.setPixelColor(x, y, QColor(value, value, value));
      }
    }
  }

  QPixmap pixmap = QPixmap::fromImage(image);
  QPainter painter(&pixmap);
  draw_thumbnail_frame(painter, tile);
  if (mask.disabled) {
    draw_thumbnail_disabled_cross(painter, tile);
  }
  return pixmap;
}

// The vector-mask thumbnail shows the baked grayscale coverage cache (areas
// outside cache_bounds are hidden, i.e. black), with the raster-mask border
// and disabled-cross conventions. It is document-shaped (or crop-shaped in
// zoomed mode) because the coverage cache is addressed in document space.
QPixmap layer_vector_mask_thumbnail(const LayerVectorMask& mask, int document_width,
                                    int document_height,
                                    const std::optional<Rect>& crop = std::nullopt, int tile_size = 28) {
  const auto preview = thumbnail_preview_space(document_width, document_height, mask.cache_bounds,
                                               QSize(document_width, document_height), crop);
  const auto tile = thumbnail_tile_size(preview.space.width(), preview.space.height(), tile_size);
  QImage image(tile.width(), tile.height(), QImage::Format_RGB888);
  image.fill(Qt::black);
  if (!mask.cache.empty() && mask.cache.format() == PixelFormat::gray8() && document_width > 0 &&
      document_height > 0) {
    for (int y = 0; y < tile.height(); ++y) {
      for (int x = 0; x < tile.width(); ++x) {
        const auto local_x = preview.source_x(x, tile.width());
        const auto local_y = preview.source_y(y, tile.height());
        std::uint8_t value = 0;
        if (local_x >= 0 && local_y >= 0 && local_x < mask.cache.width() &&
            local_y < mask.cache.height()) {
          value = *mask.cache.pixel(local_x, local_y);
        }
        if (mask.density != 255) {
          // Match vector_mask_alpha_at: alpha = coverage * d + (1 - d).
          const auto density = static_cast<int>(mask.density);
          value = static_cast<std::uint8_t>((value * density) / 255 + (255 - density));
        }
        image.setPixelColor(x, y, QColor(value, value, value));
      }
    }
  }
  QPixmap pixmap = QPixmap::fromImage(image);
  QPainter painter(&pixmap);
  draw_thumbnail_frame(painter, tile);
  if (mask.disabled) {
    draw_thumbnail_disabled_cross(painter, tile);
  }
  return pixmap;
}

// The accent of an adjustment kind's thumbnail tile and of its menu icon (adjustment_kind_menu_icon).
QColor adjustment_kind_thumbnail_accent(std::optional<AdjustmentKind> kind) {
  if (!kind.has_value()) {
    return QColor(145, 175, 215);
  }
  switch (*kind) {
    case AdjustmentKind::Levels:
      return QColor(115, 180, 255);
    case AdjustmentKind::Curves:
      return QColor(130, 210, 155);
    case AdjustmentKind::HueSaturation:
      return QColor(215, 135, 255);
    case AdjustmentKind::ColorBalance:
      return QColor(245, 190, 100);
    case AdjustmentKind::Invert:
      return QColor(200, 205, 212);
    case AdjustmentKind::Posterize:
      return QColor(95, 205, 215);
    case AdjustmentKind::Threshold:
      return QColor(235, 128, 118);
    case AdjustmentKind::BrightnessContrast:
      return QColor(250, 225, 120);
    case AdjustmentKind::Exposure:
      return QColor(255, 170, 110);
    case AdjustmentKind::ChannelMixer:
      return QColor(150, 200, 120);
    case AdjustmentKind::PhotoFilter:
      return QColor(240, 160, 90);
    case AdjustmentKind::GradientMap:
      return QColor(200, 120, 200);
    case AdjustmentKind::BlackWhite:
      return QColor(190, 190, 190);
    case AdjustmentKind::ColorLookup:
      return QColor(110, 190, 220);
    case AdjustmentKind::SelectiveColor:
      return QColor(230, 140, 170);
    case AdjustmentKind::Vibrance:
      return QColor(255, 115, 150);
    case AdjustmentKind::Grain:
      return QColor(205, 190, 165);  // color-literal-ok: each kind has its own symbol color
    case AdjustmentKind::Clarity:
      return QColor(120, 185, 205);  // color-literal-ok: each kind has its own symbol color
  }
  return QColor(145, 175, 215);
}

QColor adjustment_thumbnail_accent(const Layer& layer) {
  const auto settings = adjustment_settings_from_layer(layer);
  return adjustment_kind_thumbnail_accent(settings.has_value() ? std::optional(settings->kind) : std::nullopt);
}

QString layer_kind_name(LayerKind kind) {
  switch (kind) {
    case LayerKind::Pixel:
      return QObject::tr("Pixel Layer");
    case LayerKind::Group:
      return QObject::tr("Folder");
    case LayerKind::Adjustment:
      return QObject::tr("Adjustment Layer");
    case LayerKind::Text:
      return QObject::tr("Text Layer");
    case LayerKind::Vector:
      return QObject::tr("Vector Layer");
    case LayerKind::SmartObject:
      return QObject::tr("Smart Object");
  }
  return QObject::tr("Layer");
}

QString pixel_format_name(PixelFormat format) {
  QString depth;
  switch (format.bit_depth) {
    case BitDepth::UInt8:
      depth = QObject::tr("8-bit");
      break;
    case BitDepth::UInt16:
      depth = QObject::tr("16-bit");
      break;
    case BitDepth::Float32:
      depth = QObject::tr("32-bit float");
      break;
  }

  QString mode;
  switch (format.color_mode) {
    case ColorMode::RGB:
      mode = QObject::tr("RGB");
      break;
    case ColorMode::Grayscale:
      mode = QObject::tr("Grayscale");
      break;
    case ColorMode::CMYK:
      mode = QObject::tr("CMYK");
      break;
    case ColorMode::Lab:
      mode = QObject::tr("Lab");
      break;
  }

  return QObject::tr("%1 %2, %3 channels").arg(depth, mode).arg(format.channels);
}

QString rect_summary(Rect rect) {
  if (rect.empty()) {
    return QObject::tr("empty");
  }
  return QObject::tr("%1 x %2 at %3, %4").arg(rect.width).arg(rect.height).arg(rect.x).arg(rect.y);
}

// The bounds Properties reports: an artboard's rect, a group's content extent (a group
// holds no pixels of its own, so its bounds() is empty), otherwise the layer's own.
Rect properties_layer_bounds(const Layer& layer) {
  if (const auto& artboard = layer.artboard(); artboard.has_value()) {
    return artboard->rect;
  }
  if (layer.kind() != LayerKind::Group) {
    return layer.bounds();
  }
  Rect bounds{};
  for (const auto& child : layer.children()) {
    bounds = unite_rect(bounds, properties_layer_bounds(child));
  }
  return bounds;
}

QString layer_style_summary(const LayerStyle& style) {
  QStringList effects;
  if (!style.drop_shadows.empty()) {
    effects << QObject::tr("Drop Shadow");
  }
  if (!style.inner_shadows.empty()) {
    effects << QObject::tr("Inner Shadow");
  }
  if (!style.outer_glows.empty()) {
    effects << QObject::tr("Outer Glow");
  }
  if (!style.inner_glows.empty()) {
    effects << QObject::tr("Inner Glow");
  }
  if (!style.satins.empty()) {
    effects << QObject::tr("Satin");
  }
  if (!style.color_overlays.empty()) {
    effects << QObject::tr("Color Overlay");
  }
  if (!style.gradient_fills.empty()) {
    effects << QObject::tr("Gradient Fill");
  }
  if (!style.pattern_overlays.empty()) {
    effects << QObject::tr("Pattern Overlay");
  }
  if (!style.strokes.empty()) {
    effects << QObject::tr("Stroke");
  }
  if (!style.bevels.empty()) {
    effects << QObject::tr("Bevel");
  }
  return effects.isEmpty() ? QObject::tr("none") : effects.join(QObject::tr(", "));
}

QString light_values_text(const LightAdjustment& light) {
  return QObject::tr("Exposure %1, Contrast %2, Highlights %3, Shadows %4, Whites %5, Blacks %6")
      .arg(QString::number(light.exposure_hundredths / 100.0, 'g', 3))
      .arg(light.contrast)
      .arg(light.highlights)
      .arg(light.shadows)
      .arg(light.whites)
      .arg(light.blacks);
}

QString adjustment_settings_summary(const Layer& layer) {
  const auto settings = adjustment_settings_from_layer(layer);
  if (!settings.has_value()) {
    return QObject::tr("No editable adjustment settings");
  }
  switch (settings->kind) {
    case AdjustmentKind::Levels:
      return QObject::tr("Levels: black %1, white %2, gamma %3%, output %4-%5")
          .arg(settings->levels.black_input)
          .arg(settings->levels.white_input)
          .arg(settings->levels.gamma_percent)
          .arg(settings->levels.black_output)
          .arg(settings->levels.white_output);
    case AdjustmentKind::Curves:
      return QObject::tr("Curves: RGB %1, Red %2, Green %3, Blue %4 points")
          .arg(curve_points_for_channel(settings->curves, CurvesChannel::Rgb).size())
          .arg(curve_points_for_channel(settings->curves, CurvesChannel::Red).size())
          .arg(curve_points_for_channel(settings->curves, CurvesChannel::Green).size())
          .arg(curve_points_for_channel(settings->curves, CurvesChannel::Blue).size());
    case AdjustmentKind::HueSaturation:
      if (settings->hue_saturation.colorize) {
        return QObject::tr("Colorize: hue %1, saturation %2, lightness %3")
            .arg(settings->hue_saturation.colorize_hue)
            .arg(settings->hue_saturation.colorize_saturation)
            .arg(settings->hue_saturation.colorize_lightness);
      }
      return QObject::tr("Hue/Saturation: hue %1, saturation %2, lightness %3")
          .arg(settings->hue_saturation.hue_shift)
          .arg(settings->hue_saturation.saturation_delta)
          .arg(settings->hue_saturation.lightness_delta);
    case AdjustmentKind::ColorBalance:
      return QObject::tr("Color Balance: C/R %1, M/G %2, Y/B %3")
          .arg(settings->color_balance.cyan_red)
          .arg(settings->color_balance.magenta_green)
          .arg(settings->color_balance.yellow_blue);
    case AdjustmentKind::Invert:
      return QObject::tr("Invert");
    case AdjustmentKind::Posterize:
      return QObject::tr("Posterize: %1 levels").arg(settings->posterize.levels);
    case AdjustmentKind::Threshold:
      return QObject::tr("Threshold: level %1").arg(settings->threshold.level);
    case AdjustmentKind::Exposure:
      return QObject::tr("Exposure: %1, offset %2, gamma %3")
          .arg(QLocale().toString(settings->exposure.exposure_hundredths / 100.0, 'f', 2))
          .arg(QLocale().toString(settings->exposure.offset_ten_thousandths / 10000.0, 'f', 4))
          .arg(QLocale().toString(settings->exposure.gamma_hundredths / 100.0, 'f', 2));
    case AdjustmentKind::BrightnessContrast:
      if (const auto& light = settings->brightness_contrast.light; light.has_value()) {
        return QObject::tr("Brightness/Contrast, Light: %1").arg(light_values_text(*light));
      }
      return QObject::tr("Brightness/Contrast: brightness %1, contrast %2")
          .arg(settings->brightness_contrast.brightness)
          .arg(settings->brightness_contrast.contrast);
    case AdjustmentKind::ChannelMixer:
      if (settings->channel_mixer.monochrome) {
        return QObject::tr("Channel Mixer: monochrome %1 / %2 / %3, constant %4")
            .arg(settings->channel_mixer.gray.red)
            .arg(settings->channel_mixer.gray.green)
            .arg(settings->channel_mixer.gray.blue)
            .arg(settings->channel_mixer.gray.constant);
      }
      return QObject::tr("Channel Mixer");
    case AdjustmentKind::PhotoFilter:
      return QObject::tr("Photo Filter: density %1%").arg(clamp_photo_filter(settings->photo_filter).density);
    case AdjustmentKind::ColorLookup:
      return QObject::tr("Color Lookup: %1").arg(QString::fromStdString(settings->color_lookup.name));
    case AdjustmentKind::SelectiveColor:
      return settings->selective_color.absolute ? QObject::tr("Selective Color: absolute")
                                                : QObject::tr("Selective Color: relative");
    case AdjustmentKind::Grain:
      return QObject::tr("Grain: amount %1, size %2, roughness %3")
          .arg(settings->grain.amount)
          .arg(settings->grain.size)
          .arg(settings->grain.roughness);
    case AdjustmentKind::Clarity:
      return QObject::tr("Clarity: %1").arg(settings->clarity.clarity);
    case AdjustmentKind::Vibrance:
      if (settings->vibrance.temperature != 0 || settings->vibrance.tint != 0) {
        return QObject::tr("Vibrance: vibrance %1, saturation %2, temperature %3, tint %4")
            .arg(settings->vibrance.vibrance)
            .arg(settings->vibrance.saturation)
            .arg(settings->vibrance.temperature)
            .arg(settings->vibrance.tint);
      }
      return QObject::tr("Vibrance: vibrance %1, saturation %2")
          .arg(settings->vibrance.vibrance)
          .arg(settings->vibrance.saturation);
    case AdjustmentKind::BlackWhite: {
      const auto& bw = settings->black_white;
      return QObject::tr("Black & White: %1 / %2 / %3 / %4 / %5 / %6")
          .arg(bw.reds)
          .arg(bw.yellows)
          .arg(bw.greens)
          .arg(bw.cyans)
          .arg(bw.blues)
          .arg(bw.magentas);
    }
    case AdjustmentKind::GradientMap: {
      // Photoshop's built-in gradients carry a "$$$/key=Display Name" localization key.
      auto name = QString::fromStdString(settings->gradient_map.gradient.name);
      if (name.startsWith(QStringLiteral("$$$/")) && name.contains(QLatin1Char('='))) {
        name = name.section(QLatin1Char('='), 1);
      }
      return QObject::tr("Gradient Map: %1").arg(name);
    }
  }
  return QObject::tr("Adjustment");
}

QString format_text_points(double points) {
  auto text = QString::number(points, 'f', 2);
  while (text.contains(QLatin1Char('.')) && text.endsWith(QLatin1Char('0'))) {
    text.chop(1);
  }
  if (text.endsWith(QLatin1Char('.'))) {
    text.chop(1);
  }
  return text;
}

QString text_layer_summary(const Layer& layer, const Document& document) {
  if (!layer_is_text(layer)) {
    return QObject::tr("No editable text metadata");
  }
  const auto& metadata = layer.metadata();
  const auto value = [&metadata](const char* key, QString fallback = {}) {
    const auto found = metadata.find(key);
    return found == metadata.end() ? fallback : QString::fromStdString(found->second);
  };
  const auto text = value(kLayerMetadataText, QObject::tr("Text"));
  const auto family = value(kLayerMetadataTextFont, QObject::tr("Default"));
  const auto size_value = value(kLayerMetadataTextSize);
  bool size_ok = false;
  const auto size_pixels = size_value.toInt(&size_ok);
  const auto size = size_ok ? format_text_points(text_pixels_to_points(size_pixels, document)) : QObject::tr("?");
  const auto color = value(kLayerMetadataTextColor, QObject::tr("#000000"));
  const auto flow = value(kLayerMetadataTextFlow, QStringLiteral("point")).compare(QStringLiteral("box"),
                                                                                   Qt::CaseInsensitive) == 0
                        ? QObject::tr("Box")
                        : QObject::tr("Point");
  const auto source_block = value(kLayerMetadataTextSourceBlock);
  const auto raster_status = value(kLayerMetadataTextRasterStatus, QObject::tr("patchy_raster"));
  QStringList style;
  if (value(kLayerMetadataTextBold) == QStringLiteral("true")) {
    style << QObject::tr("bold");
  }
  if (value(kLayerMetadataTextItalic) == QStringLiteral("true")) {
    style << QObject::tr("italic");
  }
  QString source = QObject::tr("Source: Patchy text");
  if (!source_block.isEmpty()) {
    source = QObject::tr("Source: PSD %1").arg(source_block);
  }
  if (raster_status == QStringLiteral("placeholder")) {
    source += QObject::tr(" placeholder preview");
  } else if (raster_status == QStringLiteral("psd_raster_preview")) {
    source += QObject::tr(" raster preview");
  }
  return QObject::tr("%1\nFont: %2, %3 pt%4\nColor: %5\nFlow: %6\n%7")
      .arg(text.left(80), family, size, style.isEmpty() ? QString() : QObject::tr(", %1").arg(style.join(QObject::tr(", "))),
           color, flow, source);
}

int color_luminance(const QColor& color) {
  return static_cast<int>(std::round((0.2126 * color.red()) + (0.7152 * color.green()) + (0.0722 * color.blue())));
}

QColor readable_text_thumbnail_color(const QColor& preferred, const QColor& background) {
  const auto fallback = color_luminance(background) < 128 ? QColor(238, 244, 252) : QColor(32, 38, 48);
  if (!preferred.isValid()) {
    return fallback;
  }
  if (std::abs(color_luminance(preferred) - color_luminance(background)) >= 96) {
    return preferred;
  }
  return fallback;
}

// The dark tile every adjustment symbol is drawn for: the thumbnail's, and the menu icon's.
void draw_adjustment_thumbnail_background(QPainter& painter, int size) {
  QLinearGradient background(QPointF(0.0, 0.0), QPointF(0.0, static_cast<double>(size)));
  background.setColorAt(0.0, QColor(68, 76, 87));
  background.setColorAt(1.0, QColor(35, 41, 50));
  painter.fillRect(QRect(0, 0, size, size), background);
}

void draw_adjustment_thumbnail_frame(QPainter& painter, int size, const QColor& accent) {
  draw_adjustment_thumbnail_background(painter, size);
  painter.fillRect(QRect(0, 0, size, 4), accent);
  painter.fillRect(QRect(0, 4, 4, size - 4), accent.darker(118));
}

void draw_generic_adjustment_thumbnail_symbol(QPainter& painter, const QColor& accent) {
  const QRectF circle(6.0, 6.0, 16.0, 16.0);
  QPainterPath left_half;
  left_half.addEllipse(circle);
  painter.save();
  painter.setClipPath(left_half);
  painter.fillRect(QRectF(6.0, 6.0, 8.0, 16.0), QColor(238, 243, 248));
  painter.fillRect(QRectF(14.0, 6.0, 8.0, 16.0), QColor(31, 37, 46));
  painter.restore();
  painter.setPen(QPen(accent.lighter(135), 2));
  painter.setBrush(Qt::NoBrush);
  painter.drawEllipse(circle.adjusted(1.0, 1.0, -1.0, -1.0));
}

void draw_levels_adjustment_thumbnail_symbol(QPainter& painter, const LevelsAdjustment& settings,
                                             const QColor& accent) {
  constexpr std::array<int, 9> kBars{4, 8, 13, 16, 14, 11, 8, 6, 4};
  const QRectF graph(5.0, 6.0, 18.0, 16.0);
  painter.fillRect(graph, QColor(28, 34, 42));
  painter.setPen(QPen(QColor(82, 92, 106), 1));
  painter.drawLine(QPointF(5.0, 14.0), QPointF(23.0, 14.0));
  painter.drawLine(QPointF(14.0, 6.0), QPointF(14.0, 22.0));
  for (std::size_t index = 0; index < kBars.size(); ++index) {
    const auto x = 6.0 + static_cast<double>(index) * 1.9;
    const auto height = static_cast<double>(kBars[index]);
    const auto color = QColor::fromHsv(static_cast<int>(205.0 - static_cast<double>(index) * 10.0), 80, 240);
    painter.fillRect(QRectF(x, 22.0 - height, 1.25, height), color);
  }

  const auto x_for_input = [](int value) {
    return 5.0 + (static_cast<double>(std::clamp(value, 0, 255)) / 255.0) * 18.0;
  };
  const auto black_x = x_for_input(settings.black_input);
  const auto white_x = x_for_input(settings.white_input);
  painter.setPen(Qt::NoPen);
  painter.setBrush(QColor(8, 10, 13));
  painter.drawPolygon(QPolygonF{QPointF(black_x, 23.0), QPointF(black_x - 2.2, 26.0), QPointF(black_x + 2.2, 26.0)});
  painter.setBrush(accent.lighter(130));
  painter.drawPolygon(QPolygonF{QPointF(14.0, 23.0), QPointF(11.8, 26.0), QPointF(16.2, 26.0)});
  painter.setBrush(QColor(245, 248, 252));
  painter.drawPolygon(QPolygonF{QPointF(white_x, 23.0), QPointF(white_x - 2.2, 26.0), QPointF(white_x + 2.2, 26.0)});
}

void draw_curves_adjustment_thumbnail_symbol(QPainter& painter, const CurvesAdjustment& settings,
                                             const QColor& accent) {
  const QRectF graph(5.0, 6.0, 18.0, 18.0);
  painter.fillRect(graph, QColor(26, 32, 40));
  painter.setPen(QPen(QColor(83, 95, 110), 1));
  painter.drawLine(QPointF(11.0, 6.0), QPointF(11.0, 24.0));
  painter.drawLine(QPointF(17.0, 6.0), QPointF(17.0, 24.0));
  painter.drawLine(QPointF(5.0, 12.0), QPointF(23.0, 12.0));
  painter.drawLine(QPointF(5.0, 18.0), QPointF(23.0, 18.0));
  painter.setPen(QPen(QColor(210, 216, 225, 100), 1));
  painter.drawLine(QPointF(5.0, 24.0), QPointF(23.0, 6.0));

  const auto x_for_input = [](int input) {
    return 5.0 + (static_cast<double>(std::clamp(input, 0, 255)) / 255.0) * 18.0;
  };
  const auto y_for_output = [](int output) {
    return 24.0 - (static_cast<double>(std::clamp(output, 0, 255)) / 255.0) * 18.0;
  };
  const auto path_for_lut = [&](const std::array<std::uint8_t, 256>& lut) {
    QPainterPath path;
    path.moveTo(QPointF(x_for_input(0), y_for_output(lut[0])));
    for (int input = 1; input < 256; ++input) {
      path.lineTo(QPointF(x_for_input(input), y_for_output(lut[static_cast<std::size_t>(input)])));
    }
    return path;
  };
  const auto composite_lut = build_curve_lut(curve_points_for_channel(settings, CurvesChannel::Rgb));
  const auto channel_lut = build_curves_lut(settings);
  painter.setPen(QPen(QColor(235, 82, 82, 130), 1, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
  painter.drawPath(path_for_lut(channel_lut.red));
  painter.setPen(QPen(QColor(76, 218, 126, 130), 1, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
  painter.drawPath(path_for_lut(channel_lut.green));
  painter.setPen(QPen(QColor(82, 139, 244, 130), 1, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
  painter.drawPath(path_for_lut(channel_lut.blue));
  const auto curve = path_for_lut(composite_lut);
  painter.setPen(QPen(QColor(8, 13, 11, 160), 3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
  painter.drawPath(curve.translated(0.0, 1.0));
  painter.setPen(QPen(accent.lighter(135), 2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
  painter.drawPath(curve);
  painter.setBrush(QColor(238, 246, 241));
  painter.setPen(QPen(QColor(18, 34, 24), 1));
  for (const auto& point : curve_points_for_channel(settings, CurvesChannel::Rgb)) {
    painter.drawEllipse(QPointF(x_for_input(point.input), y_for_output(point.output)), 1.7, 1.7);
  }
}

void draw_hue_saturation_adjustment_thumbnail_symbol(QPainter& painter, const HueSaturationAdjustment& settings,
                                                     const QColor& accent) {
  const QRectF wheel(5.0, 5.0, 18.0, 18.0);
  QPainterPath wheel_clip;
  wheel_clip.addEllipse(wheel);
  painter.save();
  painter.setClipPath(wheel_clip);
  const auto saturation = std::clamp(210 + settings.saturation_delta, 80, 255);
  const auto value = std::clamp(235 + settings.lightness_delta, 120, 255);
  for (int slice = 0; slice < 6; ++slice) {
    const auto hue = (slice * 60 + settings.hue_shift + 360) % 360;
    painter.fillRect(QRectF(5.0 + static_cast<double>(slice) * 3.0, 5.0, 3.2, 18.0),
                     QColor::fromHsv(hue, saturation, value));
  }
  painter.restore();
  painter.setPen(QPen(QColor(246, 249, 252), 2));
  painter.setBrush(Qt::NoBrush);
  painter.drawEllipse(wheel.adjusted(1.0, 1.0, -1.0, -1.0));
  painter.setBrush(QColor(35, 41, 50));
  painter.setPen(QPen(accent.lighter(140), 1));
  painter.drawEllipse(QRectF(10.0, 10.0, 8.0, 8.0));
}

void draw_color_balance_adjustment_thumbnail_symbol(QPainter& painter, const ColorBalanceAdjustment& settings) {
  const auto draw_bar = [&painter](double y, const QColor& left, const QColor& right, int value) {
    QLinearGradient gradient(QPointF(6.0, y), QPointF(22.0, y));
    gradient.setColorAt(0.0, left);
    gradient.setColorAt(0.5, QColor(220, 224, 230));
    gradient.setColorAt(1.0, right);
    painter.setPen(QPen(QColor(20, 25, 32), 1));
    painter.setBrush(gradient);
    painter.drawRoundedRect(QRectF(6.0, y - 1.5, 16.0, 3.0), 1.5, 1.5);
    const auto x = 6.0 + (static_cast<double>(std::clamp(value, -100, 100) + 100) / 200.0) * 16.0;
    painter.setBrush(QColor(250, 252, 255));
    painter.setPen(QPen(QColor(31, 37, 46), 1));
    painter.drawEllipse(QPointF(x, y), 2.1, 2.1);
  };
  draw_bar(9.0, QColor(0, 210, 230), QColor(255, 82, 82), settings.cyan_red);
  draw_bar(15.0, QColor(235, 72, 220), QColor(70, 220, 105), settings.magenta_green);
  draw_bar(21.0, QColor(248, 222, 72), QColor(85, 130, 255), settings.yellow_blue);
}

void draw_brightness_contrast_adjustment_thumbnail_symbol(QPainter& painter, const QColor& accent) {
  // A small sun: brightness rays around a half-filled (contrast) disc.
  const QPointF center(14.0, 14.0);
  painter.setRenderHint(QPainter::Antialiasing, true);
  painter.setPen(QPen(accent.lighter(115), 1.6));
  for (int ray = 0; ray < 8; ++ray) {
    const auto angle = ray * std::numbers::pi / 4.0;
    const QPointF direction(std::cos(angle), std::sin(angle));
    painter.drawLine(center + direction * 7.0, center + direction * 9.5);
  }
  const QRectF disc(center.x() - 5.0, center.y() - 5.0, 10.0, 10.0);
  QPainterPath left_half;
  left_half.moveTo(center);
  left_half.arcTo(disc, 90.0, 180.0);
  left_half.closeSubpath();
  painter.setPen(Qt::NoPen);
  painter.setBrush(QColor(238, 243, 248));
  painter.drawEllipse(disc);
  painter.setBrush(QColor(31, 37, 46));
  painter.drawPath(left_half);
  painter.setPen(QPen(accent.lighter(115), 1.2));
  painter.setBrush(Qt::NoBrush);
  painter.drawEllipse(disc);
}

void draw_posterize_adjustment_thumbnail_symbol(QPainter& painter, const QColor& accent) {
  // A descending stair-step: the banded tone ramp posterize produces.
  constexpr int kSteps = 4;
  const QRectF graph(6.0, 7.0, 16.0, 14.0);
  painter.setPen(Qt::NoPen);
  for (int step = 0; step < kSteps; ++step) {
    const auto step_width = graph.width() / kSteps;
    const auto step_height = graph.height() * (kSteps - step) / kSteps;
    const auto gray = 70 + step * 55;
    painter.setBrush(QColor(gray, gray, gray));
    painter.drawRect(QRectF(graph.left() + step * step_width, graph.bottom() - step_height,
                            step_width, step_height));
  }
  painter.setPen(QPen(accent.lighter(120), 1.5));
  painter.setBrush(Qt::NoBrush);
  painter.drawRect(graph);
}

void draw_exposure_adjustment_thumbnail_symbol(QPainter& painter, const QColor& accent) {
  // A square split on the diagonal into a dark and a light half: the classic
  // exposure-compensation glyph.
  const QRectF square(7.0, 7.0, 14.0, 14.0);
  painter.setPen(Qt::NoPen);
  painter.fillRect(square, QColor(31, 37, 46));
  QPainterPath light;
  light.moveTo(square.topRight());
  light.lineTo(square.bottomRight());
  light.lineTo(square.bottomLeft());
  light.closeSubpath();
  painter.fillPath(light, QColor(238, 243, 248));
  painter.setPen(QPen(accent.lighter(120), 1.5));
  painter.setBrush(Qt::NoBrush);
  painter.drawRect(square);
}

void draw_threshold_adjustment_thumbnail_symbol(QPainter& painter, const QColor& accent) {
  // A hard vertical black/white split: everything below the level goes black,
  // everything above goes white.
  const QRectF square(7.0, 7.0, 14.0, 14.0);
  painter.setPen(Qt::NoPen);
  painter.fillRect(QRectF(square.left(), square.top(), square.width() / 2.0, square.height()),
                   QColor(238, 243, 248));
  painter.fillRect(QRectF(square.center().x(), square.top(), square.width() / 2.0, square.height()),
                   QColor(31, 37, 46));
  painter.setPen(QPen(accent.lighter(120), 1.5));
  painter.setBrush(Qt::NoBrush);
  painter.drawRect(square);
  painter.drawLine(QPointF(square.center().x(), square.top()), QPointF(square.center().x(), square.bottom()));
}

// Adjustment kinds Patchy keeps but cannot apply yet (#250): their display names and
// thumbnail symbols, drawn on a muted frame so they read as "not applied".
QString adjustment_placeholder_display_name(std::string_view kind) {
  if (kind == "vibrance") return QObject::tr("Vibrance");
  if (kind == "color_vibrance") return QObject::tr("Color and Vibrance");
  if (kind == "clarity_dehaze") return QObject::tr("Clarity and Dehaze");
  if (kind == "grain") return QObject::tr("Grain");
  if (kind == "light") return QObject::tr("Light", "Photoshop adjustment layer");
  if (kind == "black_white") return QObject::tr("Black & White");
  if (kind == "photo_filter") return QObject::tr("Photo Filter");
  if (kind == "channel_mixer") return QObject::tr("Channel Mixer");
  if (kind == "color_lookup") return QObject::tr("Color Lookup");
  if (kind == "gradient_map") return QObject::tr("Gradient Map");
  if (kind == "selective_color") return QObject::tr("Selective Color");
  return QObject::tr("Adjustment");
}

// The sliders a placeholder's block stores ("Clarity 40, Dehaze 30"), or empty when its kind
// has none Patchy reads (psd::adjustment_placeholder_values).
QString adjustment_placeholder_values_text(const Layer& layer) {
  const auto values = psd::adjustment_placeholder_values(layer);
  const auto kind = adjustment_placeholder_kind(layer);
  if (kind == "clarity_dehaze" && values.size() == 2U) {
    return QObject::tr("Clarity %1, Dehaze %2").arg(values[0].value).arg(values[1].value);
  }
  if (kind == "grain" && values.size() == 3U) {
    return QObject::tr("Amount %1, Size %2, Roughness %3")
        .arg(values[0].value)
        .arg(values[1].value)
        .arg(values[2].value);
  }
  if (kind == "color_vibrance" && values.size() == 4U) {
    return QObject::tr("Temperature %1, Tint %2, Vibrance %3, Saturation %4")
        .arg(values[0].value)
        .arg(values[1].value)
        .arg(values[2].value)
        .arg(values[3].value);
  }
  if (kind == "light" && values.size() == 6U) {
    return QObject::tr("Exposure %1, Contrast %2, Highlights %3, Shadows %4, Whites %5, Blacks %6")
        .arg(QString::number(values[0].value, 'g', 3))
        .arg(values[1].value)
        .arg(values[2].value)
        .arg(values[3].value)
        .arg(values[4].value)
        .arg(values[5].value);
  }
  return {};
}

// A peak with a lit and a shaded face that meet in one hard ridge.
void draw_clarity_thumbnail_symbol(QPainter& painter) {
  painter.setPen(Qt::NoPen);
  const QPointF top(13.5, 6.0);
  painter.setBrush(QColor(236, 242, 248));  // color-literal-ok: thumbnail symbol art
  painter.drawPolygon(QPolygonF({top, QPointF(5.0, 22.0), QPointF(13.0, 22.0), QPointF(11.0, 15.0)}));
  painter.setBrush(QColor(52, 104, 138));  // color-literal-ok: thumbnail symbol art
  painter.drawPolygon(QPolygonF({top, QPointF(11.0, 15.0), QPointF(13.0, 22.0), QPointF(23.0, 22.0)}));
}

void draw_placeholder_adjustment_thumbnail_symbol(QPainter& painter, std::string_view kind) {
  painter.setPen(Qt::NoPen);
  if (kind == "vibrance" || kind == "color_vibrance") {
    // A drop whose color strengthens toward its tip.
    QPainterPath drop;
    drop.moveTo(14.0, 6.0);
    drop.cubicTo(19.0, 12.0, 21.0, 15.0, 21.0, 17.0);
    drop.arcTo(QRectF(7.0, 10.0, 14.0, 13.0), 0.0, -180.0);
    drop.cubicTo(7.0, 15.0, 9.0, 12.0, 14.0, 6.0);
    QLinearGradient fill(QPointF(14.0, 23.0), QPointF(14.0, 6.0));
    fill.setColorAt(0.0, QColor(150, 150, 150));
    fill.setColorAt(1.0, QColor(255, 70, 120));
    painter.fillPath(drop, fill);
  } else if (kind == "clarity_dehaze") {
    // A peak, crisp at its top, behind two bands of haze.
    QPainterPath peak;
    peak.moveTo(6.0, 22.0);
    peak.lineTo(13.0, 7.0);
    peak.lineTo(17.0, 14.0);
    peak.lineTo(19.0, 11.0);
    peak.lineTo(22.0, 22.0);
    peak.closeSubpath();
    painter.fillPath(peak, QColor(120, 170, 220));  // color-literal-ok: thumbnail symbol art
    painter.setBrush(QColor(236, 240, 246, 150));  // color-literal-ok: thumbnail symbol art
    painter.drawRect(QRectF(6.0, 15.0, 16.0, 2.5));
    painter.setBrush(QColor(236, 240, 246, 210));  // color-literal-ok: thumbnail symbol art
    painter.drawRect(QRectF(6.0, 19.0, 16.0, 3.0));
  } else if (kind == "grain") {
    // Specks of film grain, lighter and darker, on a fixed pattern.
    constexpr std::array<std::array<int, 3>, 14> specks{{{7, 8, 235},   {12, 7, 150},  {17, 9, 215},  {21, 7, 120},
                                                         {9, 12, 130},  {14, 12, 240}, {19, 13, 165}, {7, 16, 200},
                                                         {11, 17, 110}, {16, 17, 225}, {21, 17, 145}, {8, 21, 160},
                                                         {13, 21, 230}, {18, 21, 125}}};
    for (const auto& speck : specks) {
      painter.setBrush(QColor(speck[2], speck[2], speck[2]));
      painter.drawRect(QRectF(speck[0], speck[1], 2.0, 2.0));
    }
  } else if (kind == "light") {
    // A lit bulb: warm glass over a grey screw base.
    painter.setBrush(QColor(252, 222, 130));  // color-literal-ok: thumbnail symbol art
    painter.drawEllipse(QRectF(8.0, 5.0, 12.0, 12.0));
    painter.drawRect(QRectF(11.5, 14.0, 5.0, 4.5));
    painter.setBrush(QColor(255, 246, 214));  // color-literal-ok: thumbnail symbol art
    painter.drawEllipse(QRectF(11.0, 7.5, 5.0, 5.0));
    painter.setBrush(QColor(168, 176, 188));  // color-literal-ok: thumbnail symbol art
    painter.drawRect(QRectF(11.5, 19.0, 5.0, 1.5));
    painter.drawRect(QRectF(12.25, 21.25, 3.5, 1.5));
  } else if (kind == "black_white") {
    // A disc holding a black-to-white ramp.
    QLinearGradient ramp(QPointF(6.0, 0.0), QPointF(22.0, 0.0));
    ramp.setColorAt(0.0, QColor(20, 22, 26));
    ramp.setColorAt(1.0, QColor(245, 245, 245));
    painter.setBrush(ramp);
    painter.drawEllipse(QRectF(6.0, 6.0, 16.0, 16.0));
  } else if (kind == "photo_filter") {
    // A lens ring with a warm tint laid over it.
    painter.setPen(QPen(QColor(220, 226, 234), 2.0));
    painter.setBrush(Qt::NoBrush);
    painter.drawEllipse(QRectF(6.0, 6.0, 16.0, 16.0));
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(255, 150, 40, 170));
    painter.drawEllipse(QRectF(9.0, 9.0, 10.0, 10.0));
  } else if (kind == "channel_mixer") {
    // Three channel bars at different levels.
    painter.setBrush(QColor(235, 80, 80));
    painter.drawRect(QRectF(7.0, 12.0, 4.0, 10.0));
    painter.setBrush(QColor(90, 210, 110));
    painter.drawRect(QRectF(12.0, 7.0, 4.0, 15.0));
    painter.setBrush(QColor(90, 140, 245));
    painter.drawRect(QRectF(17.0, 15.0, 4.0, 7.0));
  } else if (kind == "color_lookup") {
    // A small table of colors.
    const std::array<QColor, 9> cells{QColor(230, 80, 70),  QColor(240, 170, 60), QColor(230, 220, 90),
                                      QColor(90, 200, 120), QColor(70, 190, 200), QColor(80, 120, 230),
                                      QColor(160, 90, 220), QColor(220, 90, 170), QColor(200, 200, 200)};
    for (int index = 0; index < 9; ++index) {
      painter.setBrush(cells[static_cast<std::size_t>(index)]);
      painter.drawRect(QRectF(7.0 + (index % 3) * 5.0, 7.0 + (index / 3) * 5.0, 4.0, 4.0));
    }
  } else if (kind == "gradient_map") {
    // A ramp from dark through color to light.
    QLinearGradient ramp(QPointF(6.0, 0.0), QPointF(22.0, 0.0));
    ramp.setColorAt(0.0, QColor(30, 20, 60));
    ramp.setColorAt(0.5, QColor(220, 70, 90));
    ramp.setColorAt(1.0, QColor(255, 235, 150));
    painter.setBrush(ramp);
    painter.drawRect(QRectF(6.0, 10.0, 16.0, 8.0));
  } else if (kind == "selective_color") {
    // Four ink dots.
    const std::array<QColor, 4> inks{QColor(40, 200, 230), QColor(230, 60, 160), QColor(245, 220, 50),
                                     QColor(25, 25, 28)};
    for (int index = 0; index < 4; ++index) {
      painter.setBrush(inks[static_cast<std::size_t>(index)]);
      painter.drawEllipse(QRectF(7.0 + (index % 2) * 8.0, 7.0 + (index / 2) * 8.0, 6.0, 6.0));
    }
  }
}

void draw_invert_adjustment_thumbnail_symbol(QPainter& painter, const QColor& accent) {
  // A square split along the diagonal into a light and a dark half: a negative.
  const QRectF square(7.0, 7.0, 14.0, 14.0);
  QPainterPath upper_left;
  upper_left.moveTo(square.topLeft());
  upper_left.lineTo(square.topRight());
  upper_left.lineTo(square.bottomLeft());
  upper_left.closeSubpath();
  QPainterPath lower_right;
  lower_right.moveTo(square.topRight());
  lower_right.lineTo(square.bottomRight());
  lower_right.lineTo(square.bottomLeft());
  lower_right.closeSubpath();
  painter.setPen(Qt::NoPen);
  painter.fillPath(upper_left, QColor(238, 243, 248));
  painter.fillPath(lower_right, QColor(31, 37, 46));
  painter.setPen(QPen(accent.lighter(120), 1.5));
  painter.setBrush(Qt::NoBrush);
  painter.drawRect(square);
  painter.drawLine(square.topRight(), square.bottomLeft());
}

// The symbol of an adjustment kind in the 28 px glyph area: the Layers panel thumbnail draws it
// from the layer's settings, the menu icon from the kind's defaults (GitHub issue 803).
void draw_adjustment_kind_thumbnail_symbol(QPainter& painter, const AdjustmentSettings& settings,
                                           const QColor& accent) {
  switch (settings.kind) {
    case AdjustmentKind::Levels:
      draw_levels_adjustment_thumbnail_symbol(painter, settings.levels, accent);
      break;
    case AdjustmentKind::Curves:
      draw_curves_adjustment_thumbnail_symbol(painter, settings.curves, accent);
      break;
    case AdjustmentKind::HueSaturation:
      draw_hue_saturation_adjustment_thumbnail_symbol(painter, settings.hue_saturation, accent);
      break;
    case AdjustmentKind::ColorBalance:
      draw_color_balance_adjustment_thumbnail_symbol(painter, settings.color_balance);
      break;
    case AdjustmentKind::Invert:
      draw_invert_adjustment_thumbnail_symbol(painter, accent);
      break;
    case AdjustmentKind::Posterize:
      draw_posterize_adjustment_thumbnail_symbol(painter, accent);
      break;
    case AdjustmentKind::Threshold:
      draw_threshold_adjustment_thumbnail_symbol(painter, accent);
      break;
    case AdjustmentKind::Exposure:
      draw_exposure_adjustment_thumbnail_symbol(painter, accent);
      break;
    case AdjustmentKind::BrightnessContrast:
      if (settings.brightness_contrast.light.has_value()) {
        draw_placeholder_adjustment_thumbnail_symbol(painter, "light");
        break;
      }
      draw_brightness_contrast_adjustment_thumbnail_symbol(painter, accent);
      break;
    case AdjustmentKind::ChannelMixer:
      draw_placeholder_adjustment_thumbnail_symbol(painter, "channel_mixer");
      break;
    case AdjustmentKind::PhotoFilter:
      draw_placeholder_adjustment_thumbnail_symbol(painter, "photo_filter");
      break;
    case AdjustmentKind::GradientMap:
      draw_placeholder_adjustment_thumbnail_symbol(painter, "gradient_map");
      break;
    case AdjustmentKind::BlackWhite:
      draw_placeholder_adjustment_thumbnail_symbol(painter, "black_white");
      break;
    case AdjustmentKind::ColorLookup:
      draw_placeholder_adjustment_thumbnail_symbol(painter, "color_lookup");
      break;
    case AdjustmentKind::SelectiveColor:
      draw_placeholder_adjustment_thumbnail_symbol(painter, "selective_color");
      break;
    case AdjustmentKind::Vibrance:
      draw_placeholder_adjustment_thumbnail_symbol(painter, "vibrance");
      break;
    case AdjustmentKind::Grain:
      draw_placeholder_adjustment_thumbnail_symbol(painter, "grain");
      break;
    case AdjustmentKind::Clarity:
      draw_clarity_thumbnail_symbol(painter);
      break;
  }
}

// Photoshop's missing-font marker on a type layer's thumbnail: a warning triangle in the corner
// of the "T" tile. The layer still renders (something has to draw the glyphs), so the badge is
// the only thing telling the user the typeface on screen is not the one the file asked for.
// Drawn last, over the glyph, with a background-colored outline so it reads at 28px.
void draw_missing_font_thumbnail_badge(QPainter& painter, int size, const QColor& background) {
  constexpr qreal kBadge = 14.0;
  // Inset by the frame stroke plus the outline's own half-width, so neither the badge nor its
  // halo lands on the tile border.
  const qreal left = size - kBadge - 2.0;
  const qreal top = size - kBadge - 2.0;
  const qreal centre = left + kBadge / 2.0;
  QPainterPath triangle;
  triangle.moveTo(centre, top);
  triangle.lineTo(left + kBadge, top + kBadge);
  triangle.lineTo(left, top + kBadge);
  triangle.closeSubpath();
  // The outline is the tile's own background, so the badge reads against the glyph it overlaps
  // instead of merging with it.
  painter.setPen(QPen(background, 2.0, Qt::SolidLine, Qt::FlatCap, Qt::RoundJoin));
  painter.setBrush(theme().icon_warning);
  painter.drawPath(triangle);
  // The exclamation is punched in the background colour rather than drawn as text: a 5px glyph
  // hints into mush, while two rects stay legible at any scale factor.
  painter.setPen(Qt::NoPen);
  painter.setBrush(background);
  painter.drawRect(QRectF(centre - 1.0, top + 4.5, 2.0, 4.5));
  painter.drawRect(QRectF(centre - 1.0, top + 10.0, 2.0, 2.0));
}

// Folder, text, and adjustment layers return early with a square glyph: those
// are icons, not document previews, so neither the document rect nor the
// zoomed-mode crop applies. Glyphs are drawn in 28 px coordinates (kGlyph) and
// scaled to the tile, so a Large tile is drawn at its size, not upscaled
// (the Layers panel thumbnail size, GitHub issue 386).
QPixmap layer_content_thumbnail(const Layer& layer, int document_width, int document_height,
                                const std::optional<Rect>& crop = std::nullopt, bool font_badge = true,
                                int tile_size = 28) {
  constexpr int kGlyph = 28;
  const int kSize = std::max(1, tile_size);
  const double glyph_scale = static_cast<double>(kSize) / kGlyph;
  if (layer.kind() == LayerKind::Group && layer.artboard().has_value()) {
    // An artboard: a page in its own background color (a checker when Transparent)
    // under a name tab, like the canvas shows it.
    QPixmap pixmap(kSize, kSize);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.scale(glyph_scale, glyph_scale);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(0, 0, 0, 90));
    painter.drawRect(QRectF(5.7, 9.0, 19.0, 15.0));
    const QRectF page(4.5, 7.8, 19.0, 15.0);
    if (const auto paper = artboard_background_rgba(*layer.artboard()); paper.has_value()) {
      painter.setBrush(QColor((*paper)[0], (*paper)[1], (*paper)[2]));
      painter.drawRect(page);
    } else {
      for (int row = 0; row < 3; ++row) {
        for (int column = 0; column < 4; ++column) {
          painter.setBrush((row + column) % 2 == 0 ? checkerboard_light_square() : checkerboard_dark_square());
          painter.drawRect(QRectF(page.x() + column * page.width() / 4.0, page.y() + row * page.height() / 3.0,
                                  page.width() / 4.0, page.height() / 3.0));
        }
      }
    }
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(QColor(40, 44, 50), 1.0));
    painter.drawRect(page);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(116, 192, 255));
    painter.drawRoundedRect(QRectF(4.5, 3.6, 10.0, 2.8), 1.2, 1.2);
    return pixmap;
  }
  if (layer.kind() == LayerKind::Group) {
    QPixmap pixmap(kSize, kSize);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.scale(glyph_scale, glyph_scale);

    QPainterPath shadow;
    shadow.moveTo(4.6, 23.2);
    shadow.lineTo(4.6, 9.2);
    shadow.quadTo(4.6, 7.7, 6.1, 7.7);
    shadow.lineTo(11.8, 7.7);
    shadow.lineTo(14.0, 5.0);
    shadow.lineTo(23.0, 5.0);
    shadow.quadTo(24.6, 5.0, 24.6, 6.6);
    shadow.lineTo(24.6, 23.2);
    shadow.closeSubpath();
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(0, 0, 0, 90));
    painter.drawPath(shadow.translated(1.2, 1.4));

    QPainterPath back;
    back.moveTo(4.6, 22.6);
    back.lineTo(4.6, 9.0);
    back.quadTo(4.6, 7.6, 6.0, 7.6);
    back.lineTo(11.9, 7.6);
    back.lineTo(14.2, 4.8);
    back.lineTo(22.7, 4.8);
    back.quadTo(24.2, 4.8, 24.2, 6.3);
    back.lineTo(24.2, 22.6);
    back.closeSubpath();
    QLinearGradient back_gradient(QPointF(5.0, 5.0), QPointF(24.0, 22.0));
    back_gradient.setColorAt(0.0, QColor(255, 218, 105));
    back_gradient.setColorAt(1.0, QColor(190, 128, 32));
    painter.setBrush(back_gradient);
    painter.drawPath(back);

    QPainterPath front_outline;
    front_outline.moveTo(3.7, 13.4);
    front_outline.lineTo(25.2, 13.4);
    front_outline.lineTo(22.9, 23.3);
    front_outline.quadTo(22.6, 24.6, 21.1, 24.6);
    front_outline.lineTo(5.4, 24.6);
    front_outline.quadTo(4.2, 24.6, 3.9, 23.3);
    front_outline.closeSubpath();
    painter.setBrush(QColor(246, 200, 84));
    painter.drawPath(front_outline);

    QPainterPath front;
    front.moveTo(5.7, 15.4);
    front.lineTo(23.0, 15.4);
    front.lineTo(21.3, 22.3);
    front.lineTo(6.3, 22.3);
    front.closeSubpath();
    QLinearGradient front_gradient(QPointF(5.0, 14.0), QPointF(23.0, 23.0));
    front_gradient.setColorAt(0.0, QColor(104, 76, 31));
    front_gradient.setColorAt(1.0, QColor(56, 46, 29));
    painter.setBrush(front_gradient);
    painter.drawPath(front);

    painter.fillRect(QRectF(6.0, 14.6, 17.1, 1.0), QColor(255, 233, 132));
    painter.setPen(QPen(QColor(255, 223, 108), 1.0));
    painter.drawPath(back);
    painter.setPen(QPen(QColor(255, 231, 132), 1.0));
    painter.drawPath(front_outline);
    return pixmap;
  }
  if (layer_is_text(layer)) {
    const QColor background(35, 38, 44);
    QPixmap pixmap(kSize, kSize);
    pixmap.fill(background);
    QPainter painter(&pixmap);
    // The frame must be stroked without antialiasing: an AA 1px rect on integer
    // coordinates leaves the left/top edges as one half-covered column but
    // smears the right/bottom edges across two, which reads as a bevel.
    painter.setPen(QPen(theme().layer_thumbnail_border, 1));
    painter.drawRect(QRect(0, 0, kSize - 1, kSize - 1));
    painter.setRenderHint(QPainter::Antialiasing);
    QColor text_color;
    if (const auto found = layer.metadata().find(kLayerMetadataTextColor); found != layer.metadata().end()) {
      const QColor stored(QString::fromStdString(found->second));
      if (stored.isValid()) {
        text_color = stored;
      }
    }
    text_color = readable_text_thumbnail_color(text_color, background);
    auto font = painter.font();
    font.setBold(true);
    font.setPixelSize(std::max(6, (20 * kSize + kGlyph / 2) / kGlyph));
    painter.setFont(font);
    // Center the glyph by its actual rendered ink: font metrics can disagree with the
    // rasterizer's hinting by a pixel or two, which reads as off-center in a 28px tile.
    const auto glyph = QStringLiteral("T");
    const QPoint probe_baseline(kSize / 2, kSize * 3 / 2);
    QImage ink(kSize * 2, kSize * 2, QImage::Format_ARGB32_Premultiplied);
    ink.fill(Qt::transparent);
    {
      QPainter probe(&ink);
      probe.setRenderHint(QPainter::Antialiasing);
      probe.setFont(font);
      probe.setPen(Qt::white);
      probe.drawText(probe_baseline, glyph);
    }
    QRect ink_rect;
    for (int y = 0; y < ink.height(); ++y) {
      for (int x = 0; x < ink.width(); ++x) {
        if (qAlpha(ink.pixel(x, y)) > 32) {
          ink_rect = ink_rect.isNull() ? QRect(x, y, 1, 1) : ink_rect.united(QRect(x, y, 1, 1));
        }
      }
    }
    // Integer division floors, biasing a half-pixel remainder up/left, which offsets the
    // down/right weight the drop shadow adds.
    const QPoint baseline = probe_baseline + QPoint((kSize - ink_rect.width()) / 2 - ink_rect.x(),
                                                    (kSize - ink_rect.height()) / 2 - ink_rect.y());
    painter.setPen(QColor(12, 14, 18, 180));
    painter.drawText(baseline + QPoint(1, 1), glyph);
    painter.setPen(text_color);
    painter.drawText(baseline, glyph);
    if (font_badge && !missing_text_families_for_layer(layer).isEmpty()) {
      painter.scale(glyph_scale, glyph_scale);
      draw_missing_font_thumbnail_badge(painter, kGlyph, background);
    }
    return pixmap;
  }
  if (const auto placeholder = adjustment_placeholder_kind(layer);
      !placeholder.empty() && layer.kind() == LayerKind::Pixel) {
    QPixmap pixmap(kSize, kSize);
    pixmap.fill(QColor(35, 41, 50));
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.save();
    painter.scale(glyph_scale, glyph_scale);
    draw_adjustment_thumbnail_frame(painter, kGlyph, QColor(120, 126, 136));
    draw_placeholder_adjustment_thumbnail_symbol(painter, placeholder);
    painter.restore();
    painter.setBrush(Qt::NoBrush);
    painter.setRenderHint(QPainter::Antialiasing, false);
    painter.setPen(QPen(theme().layer_thumbnail_border, 1));
    painter.drawRect(QRect(0, 0, kSize - 1, kSize - 1));
    return pixmap;
  }
  if (layer.kind() == LayerKind::Adjustment) {
    QPixmap pixmap(kSize, kSize);
    pixmap.fill(QColor(35, 41, 50));
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    const auto settings = adjustment_settings_from_layer(layer);
    const auto accent = adjustment_thumbnail_accent(layer);
    painter.save();
    painter.scale(glyph_scale, glyph_scale);
    draw_adjustment_thumbnail_frame(painter, kGlyph, accent);
    if (!settings.has_value()) {
      draw_generic_adjustment_thumbnail_symbol(painter, accent);
    } else {
      draw_adjustment_kind_thumbnail_symbol(painter, *settings, accent);
    }
    painter.restore();
    painter.setBrush(Qt::NoBrush);
    // Crisp frame: see the text-thumbnail comment about AA rect strokes.
    painter.setRenderHint(QPainter::Antialiasing, false);
    painter.setPen(QPen(theme().layer_thumbnail_border, 1));
    painter.drawRect(QRect(0, 0, kSize - 1, kSize - 1));
    return pixmap;
  }

  // The tile is the document (or the content crop in zoomed mode), so
  // checkerboard means one of two honest things: the layer is transparent
  // there, or the layer does not reach there.
  const auto& pixels = layer.pixels();
  const auto preview = thumbnail_preview_space(document_width, document_height, layer_pixel_bounds(layer),
                                               layer_preview_source_size(layer), crop);
  const auto tile = thumbnail_tile_size(preview.space.width(), preview.space.height(), kSize);
  QImage image(tile.width(), tile.height(), QImage::Format_RGB888);
  // 7 px squares on the Medium tile, scaled with it.
  const int checker = std::max(3, (7 * kSize + kGlyph / 2) / kGlyph);
  for (int y = 0; y < tile.height(); ++y) {
    for (int x = 0; x < tile.width(); ++x) {
      const bool dark = ((x / checker) + (y / checker)) % 2 == 0;
      image.setPixelColor(x, y, dark ? QColor(204, 204, 204) : QColor(255, 255, 255));
    }
  }

  const bool eight_bit = pixels.format().bit_depth == BitDepth::UInt8;
  if (!pixels.empty() && pixels.format().channels >= 3) {
    for (int y = 0; y < tile.height(); ++y) {
      const auto source_y = preview.source_y(y, tile.height());
      if (source_y < 0 || source_y >= pixels.height()) {
        continue;
      }
      for (int x = 0; x < tile.width(); ++x) {
        const auto source_x = preview.source_x(x, tile.width());
        if (source_x < 0 || source_x >= pixels.width()) {
          continue;
        }
        // 16/32-bit layers preview through their display-encoded bytes.
        const auto deep = eight_bit ? std::array<std::uint8_t, 4>{} : display_rgba8_at(pixels, source_x, source_y);
        const auto* px = eight_bit ? pixels.pixel(source_x, source_y) : deep.data();
        const auto alpha = eight_bit && pixels.format().channels < 4 ? 255 : static_cast<int>(px[3]);
        const auto base = image.pixelColor(x, y);
        image.setPixelColor(x, y,
                            QColor((static_cast<int>(px[0]) * alpha + base.red() * (255 - alpha)) / 255,
                                   (static_cast<int>(px[1]) * alpha + base.green() * (255 - alpha)) / 255,
                                   (static_cast<int>(px[2]) * alpha + base.blue() * (255 - alpha)) / 255));
      }
    }
  }

  QPixmap pixmap = QPixmap::fromImage(image);
  QPainter painter(&pixmap);
  draw_thumbnail_frame(painter, tile);
  return pixmap;
}

// Names the adjustment kind (GitHub issue 492): the thumbnail symbol alone is not always clear.
QString adjustment_layer_thumbnail_tooltip(const Layer& layer) {
  const auto& metadata = layer.metadata();
  const auto found = metadata.find(kLayerMetadataAdjustmentType);
  const auto kind = found != metadata.end() ? adjustment_kind_from_key(found->second) : std::nullopt;
  if (!kind.has_value()) {
    return QObject::tr("Adjustment Layer");
  }
  return QObject::tr("%1 adjustment layer").arg(localized_adjustment_display_name(*kind));
}

// `report_font_problems` is false while an open session already draws the layer's missing fonts
// in installed faces (the badge is left out then too).
QString layer_content_thumbnail_tooltip(const Layer& layer, bool report_font_problems = true) {
  const auto font_problems =
      report_font_problems && layer_is_text(layer) ? text_font_problems_for_layer(layer) : TextFontProblems{};
  // The badge says "something is wrong"; the tooltip says what, and WHICH thing: "missing"
  // sends the user hunting for a font that may be installed and merely lack the glyphs. It says
  // nothing about substitution (GitHub issue 184): until an edit or transform, the layer shows
  // the pixels it was saved with, and those paths ask before they substitute.
  const auto font_problem_tooltip = [&font_problems] {
    const auto missing = font_problems.not_installed.join(QStringLiteral(", "));
    const auto glyphless = font_problems.no_glyphs.join(QStringLiteral(", "));
    if (!missing.isEmpty() && !glyphless.isEmpty()) {
      return QObject::tr("Text layer. Font is missing on this computer: %1. No glyphs for this text in: %2.")
          .arg(missing, glyphless);
    }
    if (!glyphless.isEmpty()) {
      return QObject::tr("Text layer. No glyphs for this text in: %1.").arg(glyphless);
    }
    return QObject::tr("Text layer. Font is missing on this computer: %1.").arg(missing);
  };
  if (const auto placeholder = adjustment_placeholder_kind(layer); !placeholder.empty()) {
    if (const auto values = adjustment_placeholder_values_text(layer); !values.isEmpty()) {
      return QObject::tr("%1 adjustment from Photoshop (%2). Patchy cannot apply it yet: it has no effect here and "
                         "is saved unchanged.")
          .arg(adjustment_placeholder_display_name(placeholder), values);
    }
    return QObject::tr("%1 adjustment from Photoshop. Patchy cannot apply it yet: it has no effect here and is "
                       "saved unchanged.")
        .arg(adjustment_placeholder_display_name(placeholder));
  }
  return layer_is_artboard(layer) ? QObject::tr("Artboard")
         : layer.kind() == LayerKind::Group
             ? QObject::tr("Folder layer")
             : layer.kind() == LayerKind::Adjustment
                 ? adjustment_layer_thumbnail_tooltip(layer)
                 : !font_problems.empty()
                       ? font_problem_tooltip()
                       : layer_is_text(layer)         ? QObject::tr("Text layer")
                       : layer_is_smart_object(layer) ? QObject::tr("Smart object thumbnail")
                       : layer_is_fill_layer(layer)
                           ? QObject::tr("Fill layer. Double-click to edit its settings.")
                       : layer_is_vector_shape(layer) ? QObject::tr("Shape layer thumbnail")
                                                      : QObject::tr("Layer thumbnail");
}

// The row's second line: blend mode, opacity, and the mask and clipping notes. Built
// at row creation and re-synced by refresh_layer_thumbnails, so a mode or opacity
// change shows at once (GitHub issue 236). Clipping changes rebuild the rows, so the
// row keeps its clipped state in kLayerRowDetailsClippedProperty.
constexpr char kLayerRowDetailsClippedProperty[] = "layerRowDetailsClipped";

QString layer_row_details_text(const Layer& layer, bool clipped) {
  auto detail_text = QStringLiteral("%1  %2")
                         .arg(blend_mode_name(layer.blend_mode()), opacity_text(OpacityValue::from_unit(layer.opacity())));
  if (layer.mask().has_value()) {
    detail_text += QStringLiteral("  %1").arg(QObject::tr("mask"));
  }
  if (clipped) {
    detail_text += QStringLiteral("  %1").arg(QObject::tr("clipped"));
  }
  return detail_text;
}

// The advanced blending options set away from their defaults (GitHub issue 494), in the
// Blending Options page's order; empty when the layer blends the default way. Transparency
// Shapes Layer has no control: Photoshop writes 'tsly' 0 only when it is off.
QStringList layer_advanced_blending_differences(const Layer& layer) {
  QStringList differences;
  const auto restricted = layer.channel_restriction_supported() ? layer.restricted_channels() : std::uint8_t{0};
  if ((restricted & kRestrictRed) != 0U) differences << QObject::tr("R channel off");
  if ((restricted & kRestrictGreen) != 0U) differences << QObject::tr("G channel off");
  if ((restricted & kRestrictBlue) != 0U) differences << QObject::tr("B channel off");
  if (const auto knockout = layer_knockout_setting(layer); !knockout.has_value()) {
    differences << QObject::tr("Knockout");
  } else if (*knockout == 1U) {
    differences << QObject::tr("Knockout Shallow");
  } else if (*knockout == 2U) {
    differences << QObject::tr("Knockout Deep");
  }
  const auto& style = layer.layer_style();
  if (style.layer_mask_hides_effects) differences << QObject::tr("Layer Mask Hides Effects on");
  if (style.vector_mask_hides_effects) differences << QObject::tr("Vector Mask Hides Effects on");
  if (style.blend_interior_elements) differences << QObject::tr("Blend Interior Effects as Group on");
  if (!style.blend_clipped_elements) differences << QObject::tr("Blend Clipped Layers as Group off");
  const auto& blocks = layer.unknown_psd_blocks();
  if (std::any_of(blocks.begin(), blocks.end(), [](const UnknownPsdBlock& block) {
        return block.key == "tsly" && !block.payload.empty() && block.payload[0] == 0U;
      })) {
    differences << QObject::tr("Transparency Shapes Layer off");
  }
  if (layer.blend_if_payload_status() == BlendIfPayloadStatus::Supported && !blend_if_is_identity(layer.blend_if())) {
    differences << QObject::tr("Blend If");
  }
  return differences;
}

QWidget* make_layer_row_widget(const Layer& layer, QListWidgetItem* item, QWidget* parent,
                               const std::function<QPixmap(const Layer&)>& content_thumbnail,
                               const std::function<QPixmap(const Layer&)>& mask_thumbnail, int depth = 0,
                               bool ancestors_visible = true, bool group_expanded = true,
                               LayerLockFlags ancestor_lock_flags = kLayerLockNone,
                               std::function<void(LayerId, LayerFolderToggleScope)> toggle_group_expanded = {},
                               std::function<void(LayerId, bool)> set_mask_linked = {},
                               bool content_target_active = false, bool mask_target_active = false,
                               bool smart_filter_mask_target_active = false,
                               bool smart_filter_mask_size_supported = true,
                               std::function<void(LayerId)> open_layer_styles = {},
                               std::function<void(LayerId)> open_smart_object = {},
                               std::function<void(LayerId)> open_shape_appearance = {}, bool clipped = false,
                               std::function<void(LayerId)> toggle_clipping = {},
                               std::function<void(LayerId, bool)> set_smart_filter_stack_enabled = {},
                               std::function<void(LayerId, std::size_t, bool)> set_smart_filter_enabled = {},
                               std::function<void(LayerId, std::size_t)> edit_smart_filter = {},
                               std::function<void(LayerId, std::size_t)> duplicate_smart_filter = {},
                               std::function<void(LayerId, std::size_t, int)> move_smart_filter = {},
                               std::function<void(LayerId, std::size_t)> delete_smart_filter = {},
                               std::function<void(LayerId)> delete_smart_filter_stack = {},
                               bool vector_mask_target_active = false, QSize document_size = {},
                               const std::function<std::optional<Rect>(const Layer&)>& content_crop = {},
                               bool background_row = false,
                               std::function<void(LayerId, bool)> set_layer_effects_visible = {},
                               std::function<void(LayerId, LayerStyleEffect, std::size_t, bool)>
                                   set_layer_effect_enabled = {},
                               std::function<void(LayerId, LayerStyleEffect, std::size_t)> edit_layer_effect = {},
                               bool effects_expanded = false,
                               std::function<void(LayerId)> toggle_effects_expanded = {},
                               bool smart_filters_expanded = true,
                               std::function<void(LayerId)> toggle_smart_filters_expanded = {},
                               LayerThumbnailSize thumbnail_size = kDefaultLayerThumbnailSize,
                               bool arrow_column = false,
                               std::function<void(LayerId, bool)> set_vector_mask_linked = {},
                               std::function<void()> unlock_background = {}, bool layer_linked = false,
                               std::function<void(LayerId)> select_linked = {}, bool compact_row = false,
                               bool tint_whole_row = false, const Layer* hidden_ancestor = nullptr) {
  // One crop per row for the content and Smart Filter mask previews; the layer
  // and vector mask previews frame the mask itself (raster_mask_thumbnail_crop).
  const auto thumbnail_crop = content_crop ? content_crop(layer) : std::optional<Rect>{};
  auto* row = new QWidget(parent);
  row->setObjectName(QStringLiteral("layerRowWidget"));
  row->setAttribute(Qt::WA_StyledBackground, true);
  row->setProperty("layerRowGroup", layer.kind() == LayerKind::Group);
  row->setProperty("layerRowArtboard", layer_is_artboard(layer));
  row->setProperty("layerRowSelected", false);
  row->setSizePolicy(QSizePolicy::MinimumExpanding, QSizePolicy::Preferred);
  auto* list_parent = dynamic_cast<LayerListWidget*>(parent);
  if (list_parent != nullptr) {
    row->installEventFilter(list_parent);
  }
  auto* row_layout = new QVBoxLayout(row);
  row_layout->setContentsMargins(0, 0, 0, 0);
  row_layout->setSpacing(0);

  auto* main_row = new QWidget(row);
  main_row->setObjectName(QStringLiteral("layerMainRow"));
  // Compact rows (GitHub issue 680) drop the details line, so the row can be shorter.
  main_row->setFixedHeight(layer_main_row_height(thumbnail_size, compact_row));
  main_row->setAutoFillBackground(false);
  if (list_parent != nullptr) {
    main_row->installEventFilter(list_parent);
  }
  row_layout->addWidget(main_row);

  // The layer's color label (GitHub issue 244): a strip down the row's left
  // edge, inside the base indent, so it takes no layout width and leaves the eye
  // column alone. Mouse presses pass through to the row.
  if (const auto color = layer.color_label();
      color != kLayerColorNone && color <= kLayerColorLast) {
    if (tint_whole_row) {
      new LayerRowColorTint(row, color);
      // The row's own opaque parts (lock strip, Layer Styles rows) let the tint through (QSS).
      row->setProperty("layerRowTinted", true);
    }
    auto* strip = new QWidget(main_row);
    strip->setObjectName(QStringLiteral("layerRowColorStrip"));
    const auto id = layer_color_label_id(color);
    strip->setProperty("layerColor", QString::fromLatin1(id.data(), static_cast<qsizetype>(id.size())));
    strip->setAttribute(Qt::WA_StyledBackground, true);
    strip->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    strip->setGeometry(0, 0, kLayerColorStripWidth, main_row->maximumHeight());
  }

  auto* layout = new QHBoxLayout(main_row);
  const int vertical_margin = layer_main_row_vertical_margin(compact_row);
  layout->setContentsMargins(kLayerRowBaseIndent, vertical_margin, 8, vertical_margin);
  layout->setSpacing(kLayerRowHorizontalSpacing);

  auto* visibility = new QToolButton(row);
  visibility->setObjectName(QStringLiteral("layerVisibilityCheck"));
  visibility->setCheckable(true);
  visibility->setChecked(layer.visible());
  // Inside a hidden folder the eye stays a working button (it was a disabled one that a press
  // toggled anyway) and draws dimmed, with the folder named in its tooltip (local-085).
  visibility->setProperty(kLayerEyeDimmedProperty, !ancestors_visible);
  if (!ancestors_visible && hidden_ancestor != nullptr) {
    visibility->setProperty(kLayerEyeHiddenFolderProperty, QString::fromStdString(hidden_ancestor->name()));
    visibility->setProperty(kLayerEyeHiddenFolderIsArtboardProperty, layer_is_artboard(*hidden_ancestor));
  }
  update_layer_visibility_button(visibility, layer.visible());
  visibility->setToolButtonStyle(Qt::ToolButtonIconOnly);
  // A 20 px eye (it was 16, issue 715) in the 22 px the stylesheet leaves inside the button's
  // 1 px border; the button, and with it the hit zone and the row height, stay as they were.
  visibility->setIconSize(QSize(20, 20));
  visibility->setFixedSize(22, 22);
  if (list_parent != nullptr) {
    visibility->installEventFilter(list_parent);
  }
  layout->addWidget(visibility, 0, Qt::AlignVCenter);

  const auto is_group = layer.kind() == LayerKind::Group;
  const auto indent_takes_arrow_slot = arrow_column && !is_group;
  if (depth > 0 || indent_takes_arrow_slot) {
    layout->addWidget(new LayerTreeIndentWidget(depth, indent_takes_arrow_slot, row), 0, Qt::AlignVCenter);
  }

  if (is_group) {
    auto* disclosure = new QToolButton(row);
    disclosure->setObjectName(QStringLiteral("layerFolderDisclosureButton"));
    disclosure->setCheckable(true);
    disclosure->setToolButtonStyle(Qt::ToolButtonIconOnly);
    disclosure->setFixedSize(kLayerDisclosureSlotWidth, kLayerFolderDisclosureHeight);
    // An empty folder toggles too (GitHub issue 229): a new folder can be closed before
    // anything goes in, and a PSD's closed empty folder can be opened.
    show_folder_disclosure_state(*disclosure, group_expanded);
    record_click_modifiers(disclosure);
    QObject::connect(disclosure, &QToolButton::clicked, row,
                     [parent, disclosure, id = layer.id(),
                      toggle_group_expanded = std::move(toggle_group_expanded)] {
      const auto modifiers = take_click_modifiers(disclosure);
      if (toggle_group_expanded) {
        const auto scope = (modifiers & Qt::ControlModifier) != 0 && (modifiers & Qt::AltModifier) != 0
                               ? LayerFolderToggleScope::All
                               : (modifiers & Qt::AltModifier) != 0 ? LayerFolderToggleScope::Branch
                                                                    : LayerFolderToggleScope::Single;
        QTimer::singleShot(0, parent, [id, scope, toggle_group_expanded] {
          toggle_group_expanded(id, scope);
        });
      }
    });
    layout->addWidget(disclosure, 0, Qt::AlignVCenter);
  }

  // The thumbnail size setting (GitHub issue 386): None builds no content tile at all, so
  // nothing renders one; the mask tiles stay at the Small size there.
  const auto content_tile = layer_thumbnail_tile_size(thumbnail_size);
  const auto mask_tile = layer_mask_thumbnail_tile_size(thumbnail_size);
  if (clipped) {
    // As wide as the content thumbnail and in its depth's thumbnail column, so the arrow
    // centers on the base row's thumbnail below (#397); the clipped layer's thumbnail
    // takes the next column.
    auto* clip_badge = new LayerRowFixedSizeButton(QSize(content_tile > 0 ? content_tile + 2 : 24, 24), row);
    clip_badge->setObjectName(QStringLiteral("layerClippingBadgeButton"));
    clip_badge->setToolButtonStyle(Qt::ToolButtonIconOnly);
    clip_badge->setIcon(simple_icon(QStringLiteral("clip"), &ThemePalette::layer_clip_badge));
    clip_badge->setIconSize(QSize(20, 20));
    clip_badge->setFocusPolicy(Qt::NoFocus);
    clip_badge->setToolTip(QObject::tr("Clipped to the layer below. Click to release."));
    clip_badge->setEnabled(ancestors_visible && layer.visible());
    if (list_parent != nullptr) {
      clip_badge->installEventFilter(list_parent);
    }
    QObject::connect(clip_badge, &QToolButton::clicked, row, [parent, id = layer.id(), toggle_clipping] {
      if (toggle_clipping) {
        // Deferred: the handler rebuilds the layer rows, deleting this button.
        QTimer::singleShot(0, parent, [id, toggle_clipping] { toggle_clipping(id); });
      }
    });
    layout->addWidget(clip_badge, 0, Qt::AlignVCenter);
  }

  QLabel* thumbnail = nullptr;
  if (content_tile > 0) {
    thumbnail = new QLabel(row);
    thumbnail->setObjectName(QStringLiteral("layerContentThumbnail"));
    thumbnail->setFixedSize(content_tile + 2, content_tile + 2);
    // Center the pixmap: QLabel's default left alignment piles the slack
    // (and the active-border clipping) onto the right/bottom edges.
    thumbnail->setAlignment(Qt::AlignCenter);
    thumbnail->setPixmap(content_thumbnail
                             ? content_thumbnail(layer)
                             : layer_content_thumbnail(layer, document_size.width(), document_size.height(),
                                                       thumbnail_crop, true, content_tile));
    thumbnail->setProperty(kLayerContentThumbnailRevisionProperty,
                           QVariant::fromValue<qulonglong>(static_cast<qulonglong>(layer.render_revision())));
    thumbnail->setToolTip(layer_content_thumbnail_tooltip(layer));
    thumbnail->setProperty("layerTargetActive", content_target_active);
    // Folder and artboard glyphs are icons, not tiles, so they get no slot ring (#514).
    thumbnail->setProperty("layerThumbnailSlot", layer.kind() != LayerKind::Group);
    // Thumbnails stay enabled even when the layer is hidden: a disabled QLabel
    // repaints its pixmap through the style's grayscale disabled-icon filter,
    // and Photoshop keeps hidden-layer thumbnails full color (the eye already
    // conveys visibility). Same for the mask and vector-mask previews below.
    if (list_parent != nullptr) {
      thumbnail->installEventFilter(list_parent);
    }
    layout->addWidget(thumbnail, 0, Qt::AlignVCenter);
  }

  // The chain between thumbnails: linked masks follow the layer's moves and transforms.
  // A vector mask gets its own chain before its thumbnail (Photoshop's row layout).
  const auto add_mask_link_button = [&](const QString& object_name, bool linked, bool vector_mask,
                                        std::function<void(LayerId, bool)> set_linked) {
    const auto tooltip = [vector_mask](bool checked) {
      if (vector_mask) {
        return checked ? QObject::tr("Layer and vector mask are linked. Click to unlink.")
                       : QObject::tr("Layer and vector mask are unlinked. Click to link.");
      }
      return checked ? QObject::tr("Layer and mask are linked. Click to unlink.")
                     : QObject::tr("Layer and mask are unlinked. Click to link.");
    };
    auto* link = new LayerRowFixedSizeButton(QSize(22, 24), row);
    link->setObjectName(object_name);
    link->setCheckable(true);
    link->setChecked(linked);
    link->setText(QString());
    // Both names have authored SVGs, which take their colors from the icon color map.
    link->setIcon(simple_icon(link->isChecked() ? QStringLiteral("link") : QStringLiteral("off")));
    link->setToolButtonStyle(Qt::ToolButtonIconOnly);
    link->setIconSize(QSize(19, 19));
    link->setToolTip(tooltip(link->isChecked()));
    link->setEnabled(ancestors_visible && layer.visible());
    if (list_parent != nullptr) {
      link->installEventFilter(list_parent);
    }
    QObject::connect(link, &QToolButton::toggled, row,
                     [parent, id = layer.id(), link, tooltip, set_linked = std::move(set_linked)](bool checked) {
      link->setIcon(simple_icon(checked ? QStringLiteral("link") : QStringLiteral("off")));
      link->setToolTip(tooltip(checked));
      if (set_linked) {
        QTimer::singleShot(0, parent, [id, checked, set_linked] { set_linked(id, checked); });
      }
    });
    layout->addWidget(link, 0, Qt::AlignVCenter);
  };

  if (layer.mask().has_value()) {
    // An adjustment placeholder keeps its "what is this" tooltip: it has no pixels to edit.
    if (thumbnail != nullptr && layer.kind() == LayerKind::Pixel && !layer_is_text(layer) &&
        adjustment_placeholder_kind(layer).empty()) {
      thumbnail->setToolTip(QObject::tr("Layer pixels. Click to edit them instead of the mask."));
    }
    add_mask_link_button(QStringLiteral("layerMaskLinkButton"), layer_mask_linked(layer), false,
                         std::move(set_mask_linked));

    auto* mask_preview = new QLabel(row);
    mask_preview->setObjectName(QStringLiteral("layerMaskThumbnail"));
    mask_preview->setFixedSize(mask_tile + 2, mask_tile + 2);
    mask_preview->setAlignment(Qt::AlignCenter);
    mask_preview->setPixmap(mask_thumbnail
                                ? mask_thumbnail(layer)
                                : layer_mask_thumbnail(layer, document_size.width(), document_size.height(),
                                                       raster_mask_thumbnail_crop(layer, thumbnail_crop,
                                                                                  document_size.width(),
                                                                                  document_size.height(), mask_tile),
                                                       mask_tile));
    mask_preview->setProperty(kLayerMaskThumbnailRevisionProperty,
                              QVariant::fromValue<qulonglong>(static_cast<qulonglong>(layer.render_revision())));
    mask_preview->setToolTip(resolve_modifier_names(
        QObject::tr("Layer mask. Click to edit it with the paint tools, %ALT%-click to view it, Shift-click to "
                    "disable it.")));
    mask_preview->setProperty("layerTargetActive", mask_target_active);
    if (list_parent != nullptr) {
      mask_preview->installEventFilter(list_parent);
    }
    layout->addWidget(mask_preview, 0, Qt::AlignVCenter);
  }

  if (layer.vector_mask() != nullptr) {
    add_mask_link_button(QStringLiteral("layerVectorMaskLinkButton"), !layer.vector_mask()->unlinked, true,
                         std::move(set_vector_mask_linked));
    auto* vector_mask_preview = new QLabel(row);
    vector_mask_preview->setObjectName(QStringLiteral("layerVectorMaskThumbnail"));
    vector_mask_preview->setFixedSize(mask_tile + 2, mask_tile + 2);
    vector_mask_preview->setAlignment(Qt::AlignCenter);
    vector_mask_preview->setPixmap(layer_vector_mask_thumbnail(
        *layer.vector_mask(), document_size.width(), document_size.height(),
        vector_mask_thumbnail_crop(),
        mask_tile));
    vector_mask_preview->setProperty(kLayerMaskThumbnailRevisionProperty,
                                     QVariant::fromValue<qulonglong>(static_cast<qulonglong>(layer.render_revision())));
    vector_mask_preview->setToolTip(resolve_modifier_names(
        QObject::tr("Vector mask. Click to edit its path with the pen and path tools, %CTRL%-click to "
                    "load it as a selection, %ALT%-click to view it, Shift-click to disable it.")));
    vector_mask_preview->setProperty("layerTargetActive", vector_mask_target_active);
    if (list_parent != nullptr) {
      vector_mask_preview->installEventFilter(list_parent);
    }
    layout->addWidget(vector_mask_preview, 0, Qt::AlignVCenter);
  }

  auto* text_column = new QVBoxLayout();
  text_column->setContentsMargins(0, 0, 0, 0);
  text_column->setSpacing(0);
  layout->addLayout(text_column, 1);

  const auto display_name = QString::fromStdString(layer.name());
  auto* name = new LayerRowElidingLabel(display_name, row);
  name->setObjectName(QStringLiteral("layerRowName"));
  name->setTextFormat(Qt::PlainText);
  // A few characters stay readable however many badges the row carries: past this the lock
  // badges fold into one (LayerRowLockStrip).
  name->setMinimumWidth(name->fontMetrics().horizontalAdvance(QStringLiteral("Www…")));
  name->setEnabled(ancestors_visible && layer.visible());
  if (list_parent != nullptr) {
    name->installEventFilter(list_parent);
  }
  text_column->addWidget(name);

  auto* details = new LayerRowElidingLabel(layer_row_details_text(layer, clipped), row);
  details->setObjectName(QStringLiteral("layerRowDetails"));
  details->setProperty(kLayerRowDetailsClippedProperty, clipped);
  details->setTextFormat(Qt::PlainText);
  details->setEnabled(ancestors_visible && layer.visible());
  if (list_parent != nullptr) {
    details->installEventFilter(list_parent);
  }
  // Compact rows (GitHub issue 680) keep the label, hidden and out of the layout, so
  // refresh_layer_thumbnails still re-syncs its text. An empty details layout in the text column
  // would cap the column's maximum width at 0 and spread the row's controls.
  QHBoxLayout* details_row = nullptr;
  if (compact_row) {
    details->hide();
  } else {
    details_row = new QHBoxLayout();
    details_row->setContentsMargins(0, 0, 0, 0);
    details_row->setSpacing(3);
    details_row->addWidget(details, 1, Qt::AlignVCenter);
  }

  // The old "fx"/"smart" text badges are icon buttons now: clicking one opens the
  // layer styles dialog / the smart object contents for this row's layer.
  // The badges form their own column after the text column, centered on the
  // row: inside the details row they sat on the "Normal 100%" line, below the
  // row's middle (GitHub issue 134).
  auto* badge_row = new QHBoxLayout();
  badge_row->setContentsMargins(0, 0, 0, 0);
  badge_row->setSpacing(3);
  const auto add_badge_button = [&](const QString& object_name, const QString& icon_key,
                                    const QString& tooltip, std::function<void(LayerId)> open) {
    auto* badge = new LayerRowBadgeButton(row);
    badge->setObjectName(object_name);
    badge->setToolButtonStyle(Qt::ToolButtonIconOnly);
    badge->setIcon(simple_icon(icon_key));
    badge->setIconSize(QSize(16, 16));
    badge->setFixedSize(LayerRowBadgeButton::kSide, LayerRowBadgeButton::kSide);
    badge->setFocusPolicy(Qt::NoFocus);
    badge->setToolTip(tooltip);
    badge->setProperty(kLayerRowBadgeDimmedProperty, !(ancestors_visible && layer.visible()));
    if (list_parent != nullptr) {
      badge->installEventFilter(list_parent);
    }
    QObject::connect(badge, &QToolButton::clicked, row,
                     [parent, id = layer.id(), open = std::move(open)] {
      if (open) {
        // Deferred: the handler can rebuild the layer rows, deleting this button.
        QTimer::singleShot(0, parent, [id, open] { open(id); });
      }
    });
    badge_row->addWidget(badge, 0, Qt::AlignVCenter);
    return badge;
  };
  if (const auto differences = layer_advanced_blending_differences(layer); !differences.isEmpty()) {
    add_badge_button(QStringLiteral("layerBlendingBadgeButton"), QStringLiteral("badge-blending"),
                     QObject::tr("Advanced blending: %1. Click to open Blending Options.")
                         .arg(differences.join(QStringLiteral(", "))),
                     open_layer_styles);
  }
  if (layer.layer_style().effect_count() > 0) {
    // Hidden effects keep the badge (Photoshop does the same): the rows below list them.
    // badge-fx.svg, not the shared effects.svg: badge art needs heavier strokes
    // to stay readable standing alone at row scale.
    add_badge_button(QStringLiteral("layerFxBadgeButton"), QStringLiteral("badge-fx"),
                     QObject::tr("Layer styles. Click to edit them."), std::move(open_layer_styles));
  }
  if (layer_is_smart_object(layer)) {
    const bool linked = smart_object_lock_reason(layer) == "external";
    auto* smart_badge = add_badge_button(
        QStringLiteral("layerSmartObjectBadgeButton"),
        linked ? QStringLiteral("smart-object-linked") : QStringLiteral("smart-object"),
        linked ? QObject::tr("Linked smart object. Click to open the linked file.")
               : QObject::tr("Smart object. Click to edit its contents."),
        std::move(open_smart_object));
    smart_badge->setProperty("smartObjectLinked", linked);
  }
  if (layer_is_fill_layer(layer)) {
    // A fill layer has no shape to show (GitHub issue 580 follow-up): its badge is a fill
    // glyph that opens the fill settings, as the row's double-click does (GitHub #607).
    add_badge_button(QStringLiteral("layerFillBadgeButton"), QStringLiteral("badge-fill"),
                     QObject::tr("Fill layer. Click to edit its fill settings."),
                     std::move(open_shape_appearance));
  } else if (layer_is_vector_shape(layer)) {
    // Shape layers bake their pixels, so the thumbnail alone cannot
    // reveal the vector content; the badge makes it explicit (and opens the
    // appearance editor, mirroring the fx badge).
    add_badge_button(QStringLiteral("layerVectorBadgeButton"), QStringLiteral("badge-vector"),
                     QObject::tr("Vector shape layer. Click to edit its appearance."),
                     std::move(open_shape_appearance));
  }
  if (layer_linked) {
    // Layer linking (GitHub issue 656): the row's partners move and transform with it.
    add_badge_button(QStringLiteral("layerLinkBadgeButton"), QStringLiteral("link"),
                     QObject::tr("Linked layer. Click to select the layers linked to it."),
                     std::move(select_linked));
  }
  if (details_row != nullptr) {
    text_column->addLayout(details_row);
  }
  layout->addLayout(badge_row, 0);

  const auto direct_lock_flags = layer_lock_flags(layer);
  const auto effective_lock_flags = ancestor_lock_flags | direct_lock_flags;
  auto* lock_badges = new LayerRowLockStrip(main_row);
  QStringList lock_tooltips;
  bool every_lock_inherited = true;
  if (background_row) {
    // The Background's mark (GitHub issue 274): one padlock, like Photoshop's, that names the
    // layer; its transparency, position and auto-nest locks (lspf 0xd) need no badges of their own.
    // A click runs Layer from Background (GitHub #629).
    const bool clickable = static_cast<bool>(unlock_background);
    auto* badge = make_layer_lock_badge(kLayerLockNone, false, row, list_parent, std::move(unlock_background));
    badge->setProperty("layerBackgroundBadge", true);
    if (clickable) {
      badge->setCursor(Qt::PointingHandCursor);
    }
    badge->setToolTip(QObject::tr("Background: it stays at the bottom of the stack, with no transparency or "
                                  "layer styles. Click to make it an ordinary layer."));
    lock_badges->add_badge(badge);
  }
  for (const auto flag : {kLayerLockTransparentPixels, kLayerLockImagePixels, kLayerLockPosition,
                          kLayerLockArtboardAutonest}) {
    if ((effective_lock_flags & flag) == kLayerLockNone) {
      continue;
    }
    if (background_row && flag != kLayerLockImagePixels) {
      continue;
    }
    const bool inherited = (ancestor_lock_flags & flag) != kLayerLockNone &&
                           (direct_lock_flags & flag) == kLayerLockNone;
    lock_badges->add_badge(make_layer_lock_badge(flag, inherited, row, list_parent));
    lock_tooltips << layer_lock_flag_tooltip(flag, inherited);
    every_lock_inherited = every_lock_inherited && inherited;
  }
  if (lock_tooltips.size() > 1) {
    auto* summary = make_layer_lock_badge(kLayerLockAll, every_lock_inherited, row, list_parent);
    summary->setToolTip(lock_tooltips.join(QLatin1Char('\n')));
    lock_badges->set_summary(summary);
  }
  if (lock_badges->empty()) {
    delete lock_badges;
  } else {
    layout->addWidget(lock_badges, 0, Qt::AlignVCenter);
  }

  QObject::connect(visibility, &QToolButton::toggled, row, [item, visibility](bool checked) {
    update_layer_visibility_button(visibility, checked);
    if (item != nullptr && item->checkState() != (checked ? Qt::Checked : Qt::Unchecked)) {
      item->setCheckState(checked ? Qt::Checked : Qt::Unchecked);
    }
  });

  // Nested rows under the main row: the Smart Filter stack and the layer's effects share
  // the height, indent, eye button style and tooltip plumbing.
  constexpr int kNestedRowHeight = 26;
  constexpr int kNestedRowSpacing = 5;
  // Every nested eye but the Layer Styles header's sits this far in: past that header's
  // disclosure arrow slot (kLayerDisclosureSlotWidth) and the row spacing. So all
  // the Smart Filter and effect eyes share one column and their names line up (issues 256, 349).
  constexpr int kNestedEyeIndent = kLayerDisclosureSlotWidth + kNestedRowSpacing;
  const auto nested_button_style = QStringLiteral(
      "QToolButton { background: transparent; border: 1px solid transparent; border-radius: 3px; padding: 0; "
      "min-width: 20px; max-width: 20px; min-height: 20px; max-height: 20px; } "
      "QToolButton:hover { background: @layer_button_hover_bg; border-color: @layer_button_hover_border; } "
      "QToolButton:disabled { background: transparent; border-color: transparent; }");
  const auto configure_nested_visibility_button = [&](QToolButton* button, bool visible,
                                                       const QString& visible_tooltip,
                                                       const QString& hidden_tooltip, bool allowed,
                                                       const QString& blocked_tooltip) {
    button->setCheckable(true);
    button->setChecked(visible);
    button->setText(QString());
    button->setIcon(simple_icon(visible ? QStringLiteral("eye") : QStringLiteral("eyeOff"),
                                visible ? theme().layer_eye_on : theme().layer_eye_off));
    button->setIconSize(QSize(16, 16));
    button->setFixedSize(20, 20);
    button->setFocusPolicy(Qt::NoFocus);
    set_themed_style(*button, nested_button_style);
    button->setToolTip(allowed ? (visible ? visible_tooltip : hidden_tooltip) : blocked_tooltip);
    button->setEnabled(allowed && ancestors_visible);
    if (list_parent != nullptr) {
      button->installEventFilter(list_parent);
    }
  };
  // `row_tooltip`, when set, explains why the row's controls are disabled.
  const auto make_nested_row = [&](const QString& object_name, int extra_indent, const QString& row_tooltip) {
    auto* nested_row = new QWidget(row);
    nested_row->setObjectName(object_name);
    nested_row->setFixedHeight(kNestedRowHeight);
    nested_row->setAutoFillBackground(false);
    if (!row_tooltip.isEmpty()) {
      nested_row->setToolTip(row_tooltip);
    }
    if (list_parent != nullptr) {
      nested_row->installEventFilter(list_parent);
    }
    auto* nested_layout = new QHBoxLayout(nested_row);
    // Under the main row's thumbnail column: past the eye, the depth's indent and the arrow slot.
    const auto indent = kLayerRowBaseIndent + 22 + kLayerRowHorizontalSpacing + std::max(0, depth) * kLayerChildIndent +
                        (arrow_column || is_group ? kLayerDisclosureSlotWidth + kLayerRowHorizontalSpacing : 0) +
                        extra_indent;
    nested_layout->setContentsMargins(indent, 1, 8, 1);
    nested_layout->setSpacing(kNestedRowSpacing);
    row_layout->addWidget(nested_row);
    return std::pair{nested_row, nested_layout};
  };

  if (const auto* smart_filters = layer.smart_filter_stack(); smart_filters != nullptr) {
    const auto stack_supported =
        smart_filters->support == SmartFilterStackSupport::Supported;
    const auto smart_object_lock = smart_object_lock_reason(layer);
    const auto image_pixels_locked =
        (effective_lock_flags & kLayerLockImagePixels) != kLayerLockNone;
    const auto controls_supported =
        stack_supported &&
        (smart_object_lock.empty() || smart_object_lock == "external") &&
        !image_pixels_locked;
    // Hiding, showing and deleting work on any stack whose native shape Patchy can rewrite,
    // even one running a filter Patchy does not model, as long as Patchy renders what would
    // then run (GitHub issue 243). Each control checks its own result.
    const auto stack_changeable =
        smart_filters->native_shape_supported &&
        smart_object_lock_allows_smart_filter_edits(smart_object_lock) && !image_pixels_locked;
    const auto renders = [](const SmartFilterStack& candidate) {
      return smart_filter_stack_support(candidate) == SmartFilterStackSupport::Supported;
    };
    const auto preservation_tooltip = image_pixels_locked
        ? QObject::tr("Layer pixels are locked.")
        : stack_supported
            ? QObject::tr(
              "This Smart Object is preview-locked. Its Smart Filters are preserved unchanged.")
            : QObject::tr(
              "This Smart Filter stack contains unsupported Photoshop data. Patchy preserves it unchanged, so the "
              "controls are disabled.");
    const auto mask_pixmap = [&layer, document_size, &thumbnail_crop](const SmartFilterMask& mask) {
      constexpr int kSize = 22;
      const auto has_pixels = is_coverage_buffer(mask.pixels);
      const auto preview = thumbnail_preview_space(
          document_size.width(), document_size.height(), mask.bounds,
          has_pixels ? QSize(mask.pixels.width(), mask.pixels.height())
                     : layer_preview_source_size(layer),
          thumbnail_crop);
      const auto tile = thumbnail_tile_size(preview.space.width(), preview.space.height(), kSize);
      QImage image(tile.width(), tile.height(), QImage::Format_RGB888);
      image.fill(QColor(mask.default_color, mask.default_color, mask.default_color));
      if (has_pixels) {
        for (int y = 0; y < tile.height(); ++y) {
          const auto source_y = preview.source_y(y, tile.height());
          if (source_y < 0 || source_y >= mask.pixels.height()) {
            continue;
          }
          for (int x = 0; x < tile.width(); ++x) {
            const auto source_x = preview.source_x(x, tile.width());
            if (source_x < 0 || source_x >= mask.pixels.width()) {
              continue;
            }
            const auto value = coverage8_at(mask.pixels, source_x, source_y);
            image.setPixelColor(x, y, QColor(value, value, value));
          }
        }
      }
      QPixmap pixmap = QPixmap::fromImage(image);
      QPainter painter(&pixmap);
      draw_thumbnail_frame(painter, tile);
      if (!mask.enabled) {
        draw_thumbnail_disabled_cross(painter, tile);
      }
      return pixmap;
    };
    const auto nested_row_tooltip = stack_changeable ? QString() : preservation_tooltip;
    // The header leads with a disclosure arrow like the Layer Styles header (issue 361); its eye
    // then sits in the same column as the Layer Styles eye.
    auto [header, header_layout] =
        make_nested_row(QStringLiteral("layerSmartFiltersRow"), 0, nested_row_tooltip);
    auto* smart_filters_disclosure = new QToolButton(header);
    smart_filters_disclosure->setObjectName(QStringLiteral("layerSmartFiltersDisclosureButton"));
    smart_filters_disclosure->setCheckable(true);
    smart_filters_disclosure->setChecked(smart_filters_expanded);
    smart_filters_disclosure->setArrowType(smart_filters_expanded ? Qt::DownArrow : Qt::RightArrow);
    smart_filters_disclosure->setToolButtonStyle(Qt::ToolButtonIconOnly);
    smart_filters_disclosure->setFixedSize(kLayerDisclosureSlotWidth, kLayerFolderDisclosureHeight);
    smart_filters_disclosure->setFocusPolicy(Qt::NoFocus);
    smart_filters_disclosure->setToolTip(smart_filters_expanded ? QObject::tr("Collapse the Smart Filter rows")
                                                                : QObject::tr("Expand the Smart Filter rows"));
    if (list_parent != nullptr) {
      smart_filters_disclosure->installEventFilter(list_parent);
    }
    QObject::connect(smart_filters_disclosure, &QToolButton::clicked, row,
                     [parent, id = layer.id(), toggle_smart_filters_expanded] {
      if (toggle_smart_filters_expanded) {
        // Deferred: the toggle rebuilds the rows, deleting this button.
        QTimer::singleShot(0, parent, [id, toggle_smart_filters_expanded] { toggle_smart_filters_expanded(id); });
      }
    });
    header_layout->addWidget(smart_filters_disclosure, 0, Qt::AlignVCenter);
    auto* stack_visibility = new QToolButton(header);
    stack_visibility->setObjectName(QStringLiteral("layerSmartFiltersVisibilityButton"));
    auto toggled_stack = *smart_filters;
    toggled_stack.enabled = !toggled_stack.enabled;
    configure_nested_visibility_button(
        stack_visibility, smart_filters->enabled,
        QObject::tr("Smart Filters visible. Click to hide."),
        QObject::tr("Smart Filters hidden. Click to show."),
        stack_changeable && renders(toggled_stack),
        stack_changeable ? smart_filter_unmodeled_show_message() : preservation_tooltip);
    QObject::connect(
        stack_visibility, &QToolButton::toggled, row,
        [parent, id = layer.id(), stack_visibility, set_smart_filter_stack_enabled](bool checked) {
          stack_visibility->setIcon(simple_icon(
              checked ? QStringLiteral("eye") : QStringLiteral("eyeOff"),
              checked ? theme().layer_eye_on : theme().layer_eye_off));
          stack_visibility->setToolTip(checked ? QObject::tr("Smart Filters visible. Click to hide.")
                                               : QObject::tr("Smart Filters hidden. Click to show."));
          if (set_smart_filter_stack_enabled) {
            QTimer::singleShot(0, parent,
                               [id, checked, set_smart_filter_stack_enabled] {
              set_smart_filter_stack_enabled(id, checked);
            });
          }
        });
    header_layout->addWidget(stack_visibility, 0, Qt::AlignVCenter);

    auto* header_label = new LayerRowElidingLabel(QObject::tr("Smart Filters"), header);
    header_label->setObjectName(QStringLiteral("layerSmartFiltersLabel"));
    auto header_font = header_label->font();
    header_font.setBold(true);
    header_label->setFont(header_font);
    header_label->setEnabled(ancestors_visible && layer.visible());
    if (list_parent != nullptr) {
      header_label->installEventFilter(list_parent);
    }
    header_layout->addWidget(header_label, 1, Qt::AlignVCenter);

    if (!smart_filters->mask.pixels.empty()) {
      auto* smart_filter_mask_thumbnail = new QLabel(header);
      smart_filter_mask_thumbnail->setObjectName(QStringLiteral("layerSmartFilterMaskThumbnail"));
      smart_filter_mask_thumbnail->setFixedSize(22, 22);
      smart_filter_mask_thumbnail->setAlignment(Qt::AlignCenter);
      smart_filter_mask_thumbnail->setPixmap(mask_pixmap(smart_filters->mask));
      smart_filter_mask_thumbnail->setToolTip(
          controls_supported && smart_filter_mask_size_supported
              ? resolve_modifier_names(QObject::tr(
                    "Shared Smart Filter mask. Click to edit it, %CTRL%-click to load it as a selection, %ALT%-click to view it, or Shift-click to disable it."))
              : smart_filter_mask_size_supported
                    ? preservation_tooltip
                    : QObject::tr(
                          "This Smart Filter mask can only be preserved, not edited"));
      smart_filter_mask_thumbnail->setProperty(
          "layerTargetActive", smart_filter_mask_target_active);
      smart_filter_mask_thumbnail->setEnabled(controls_supported &&
                                              smart_filter_mask_size_supported &&
                                              ancestors_visible &&
                                              layer.visible());
      if (list_parent != nullptr) {
        smart_filter_mask_thumbnail->installEventFilter(list_parent);
      }
      header_layout->addWidget(smart_filter_mask_thumbnail, 0, Qt::AlignVCenter);
    }

    auto* stack_more_button = new QToolButton(header);
    stack_more_button->setObjectName(QStringLiteral("layerSmartFiltersMoreButton"));
    stack_more_button->setText(QString::fromUtf8("\xE2\x8B\xAF"));
    {
      auto stack_more_font = stack_more_button->font();
      stack_more_font.setBold(true);
      stack_more_font.setPointSize(std::max(11, stack_more_font.pointSize()));
      stack_more_button->setFont(stack_more_font);
    }
    stack_more_button->setFixedSize(20, 20);
    stack_more_button->setFocusPolicy(Qt::NoFocus);
    set_themed_style(*stack_more_button,
                     nested_button_style +
                         QStringLiteral(" QToolButton::menu-indicator { image: none; width: 0px; }"));
    stack_more_button->setToolTip(stack_changeable ? QObject::tr("Smart Filters actions")
                                                   : preservation_tooltip);
    stack_more_button->setEnabled(stack_changeable && ancestors_visible);
    stack_more_button->setPopupMode(QToolButton::InstantPopup);
    if (list_parent != nullptr) {
      stack_more_button->installEventFilter(list_parent);
    }
    auto* stack_menu = new QMenu(stack_more_button);
    stack_menu->setToolTipsVisible(true);
    stack_more_button->setMenu(stack_menu);
    // The same change as the header eye, named in the menu (GitHub issue 243).
    auto* stack_visibility_action =
        stack_menu->addAction(smart_filters->enabled ? QObject::tr("Hide All Smart Filters")
                                                     : QObject::tr("Show All Smart Filters"));
    stack_visibility_action->setObjectName(QStringLiteral("layerSmartFiltersVisibilityAction"));
    const bool stack_toggle_allowed = stack_changeable && renders(toggled_stack);
    stack_visibility_action->setEnabled(stack_toggle_allowed && ancestors_visible);
    if (!stack_toggle_allowed && stack_changeable) {
      stack_visibility_action->setToolTip(smart_filter_unmodeled_show_message());
    }
    QObject::connect(stack_visibility_action, &QAction::triggered, row,
                     [parent, id = layer.id(), show = !smart_filters->enabled, set_smart_filter_stack_enabled] {
      if (set_smart_filter_stack_enabled) {
        QTimer::singleShot(0, parent, [id, show, set_smart_filter_stack_enabled] {
          set_smart_filter_stack_enabled(id, show);
        });
      }
    });
    stack_menu->addSeparator();
    auto* delete_stack_action = stack_menu->addAction(QObject::tr("Delete All Smart Filters"));
    delete_stack_action->setObjectName(QStringLiteral("layerSmartFiltersDeleteAction"));
    delete_stack_action->setEnabled(stack_changeable && ancestors_visible);
    QObject::connect(delete_stack_action, &QAction::triggered, row,
                     [parent, id = layer.id(), delete_smart_filter_stack] {
      if (delete_smart_filter_stack) {
        QTimer::singleShot(0, parent, [id, delete_smart_filter_stack] { delete_smart_filter_stack(id); });
      }
    });
    header_layout->addWidget(stack_more_button, 0, Qt::AlignVCenter);

    for (std::size_t execution_index = smart_filters_expanded ? smart_filters->entries.size() : 0U;
         execution_index-- > 0;) {
      const auto& entry = smart_filters->entries[execution_index];
      const bool entry_modeled = entry.kind != SmartFilterKind::Unsupported;
      auto [entry_row, entry_layout] =
          make_nested_row(QStringLiteral("layerSmartFilterEntryRow"), kNestedEyeIndent, nested_row_tooltip);
      entry_row->setProperty("smartFilterExecutionIndex",
                             QVariant::fromValue<qulonglong>(
                                 static_cast<qulonglong>(execution_index)));

      auto* entry_visibility = new QToolButton(entry_row);
      entry_visibility->setObjectName(QStringLiteral("layerSmartFilterVisibilityButton"));
      entry_visibility->setProperty("smartFilterExecutionIndex",
                                    QVariant::fromValue<qulonglong>(
                                        static_cast<qulonglong>(execution_index)));
      auto toggled_entry = *smart_filters;
      toggled_entry.entries[execution_index].enabled = !entry.enabled;
      configure_nested_visibility_button(
          entry_visibility, entry.enabled,
          QObject::tr("Smart Filter visible. Click to hide."),
          QObject::tr("Smart Filter hidden. Click to show."),
          stack_changeable && renders(toggled_entry),
          !stack_changeable  ? preservation_tooltip
          : entry.enabled    ? smart_filter_unmodeled_left_running_message()
                             : smart_filter_unmodeled_show_message());
      QObject::connect(
          entry_visibility, &QToolButton::toggled, row,
          [parent, id = layer.id(), execution_index, entry_visibility,
           set_smart_filter_enabled](bool checked) {
            entry_visibility->setIcon(simple_icon(
                checked ? QStringLiteral("eye") : QStringLiteral("eyeOff"),
                checked ? theme().layer_eye_on : theme().layer_eye_off));
            entry_visibility->setToolTip(checked ? QObject::tr("Smart Filter visible. Click to hide.")
                                                 : QObject::tr("Smart Filter hidden. Click to show."));
            if (set_smart_filter_enabled) {
              QTimer::singleShot(0, parent,
                                 [id, execution_index, checked,
                                  set_smart_filter_enabled] {
                set_smart_filter_enabled(id, execution_index, checked);
              });
            }
          });
      entry_layout->addWidget(entry_visibility, 0, Qt::AlignVCenter);

      QString entry_name;
      QString entry_tooltip;
      if (entry.kind == SmartFilterKind::GaussianBlur) {
        entry_name = QObject::tr("Gaussian Blur");
        entry_tooltip = entry_name;
        if (const auto* gaussian =
                std::get_if<GaussianBlurSmartFilter>(&entry.parameters);
            gaussian != nullptr) {
          auto radius = QString::number(gaussian->radius_pixels, 'f', 2);
          while (radius.endsWith(QLatin1Char('0'))) {
            radius.chop(1);
          }
          if (radius.endsWith(QLatin1Char('.'))) {
            radius.chop(1);
          }
          entry_tooltip += QObject::tr(" (%1 px)").arg(radius);
        }
      } else if (entry.kind == SmartFilterKind::HighPass) {
        entry_name = QObject::tr("High Pass");
        entry_tooltip = entry_name;
        if (const auto* high_pass =
                std::get_if<HighPassSmartFilter>(&entry.parameters);
            high_pass != nullptr) {
          auto radius = QString::number(high_pass->radius_pixels, 'f', 2);
          while (radius.endsWith(QLatin1Char('0'))) {
            radius.chop(1);
          }
          if (radius.endsWith(QLatin1Char('.'))) {
            radius.chop(1);
          }
          entry_tooltip += QObject::tr(" (%1 px)").arg(radius);
        }
      } else if (entry.kind == SmartFilterKind::Median) {
        entry_name = QObject::tr("Median");
        entry_tooltip = entry_name;
        if (const auto* median =
                std::get_if<MedianSmartFilter>(&entry.parameters);
            median != nullptr) {
          auto radius = QString::number(median->radius_pixels, 'f', 2);
          while (radius.endsWith(QLatin1Char('0'))) {
            radius.chop(1);
          }
          if (radius.endsWith(QLatin1Char('.'))) {
            radius.chop(1);
          }
          entry_tooltip += QObject::tr(" (%1 px)").arg(radius);
        }
      } else if (entry.kind == SmartFilterKind::DustAndScratches) {
        entry_name = QObject::tr("Dust & Scratches");
        entry_tooltip = entry_name;
        if (const auto* dust =
                std::get_if<DustAndScratchesSmartFilter>(&entry.parameters);
            dust != nullptr) {
          entry_tooltip += QObject::tr(" (Radius %1 px, Threshold %2)")
                               .arg(dust->radius_pixels)
                               .arg(dust->threshold);
        }
      } else if (entry.kind == SmartFilterKind::SurfaceBlur) {
        entry_name = QObject::tr("Surface Blur");
        entry_tooltip = entry_name;
        if (const auto* surface =
                std::get_if<SurfaceBlurSmartFilter>(&entry.parameters);
            surface != nullptr) {
          auto radius = QString::number(surface->radius_pixels, 'f', 2);
          while (radius.endsWith(QLatin1Char('0'))) {
            radius.chop(1);
          }
          if (radius.endsWith(QLatin1Char('.'))) {
            radius.chop(1);
          }
          entry_tooltip += QObject::tr(" (Radius %1 px, Threshold %2)")
                               .arg(radius)
                               .arg(surface->threshold);
        }
      } else if (entry.kind == SmartFilterKind::UnsharpMask) {
        entry_name = QObject::tr("Unsharp Mask");
        entry_tooltip = entry_name;
        if (const auto *unsharp =
                std::get_if<UnsharpMaskSmartFilter>(&entry.parameters);
            unsharp != nullptr) {
          auto radius = QString::number(unsharp->radius_pixels, 'f', 2);
          while (radius.endsWith(QLatin1Char('0'))) {
            radius.chop(1);
          }
          if (radius.endsWith(QLatin1Char('.'))) {
            radius.chop(1);
          }
          entry_tooltip +=
              QObject::tr(" (Amount %1%, Radius %2 px, Threshold %3)")
                  .arg(QString::number(unsharp->amount_percent, 'g', 6))
                  .arg(radius)
                  .arg(unsharp->threshold);
        }
      } else if (entry.kind == SmartFilterKind::MotionBlur) {
        entry_name = QObject::tr("Motion Blur");
        entry_tooltip = entry_name;
        if (const auto *motion =
                std::get_if<MotionBlurSmartFilter>(&entry.parameters);
            motion != nullptr) {
          entry_tooltip += QObject::tr(" (Angle %1 degrees, Distance %2 px)")
                               .arg(motion->angle_degrees)
                               .arg(motion->distance_pixels);
        }
      } else if (entry.kind == SmartFilterKind::PlasticWrap) {
        entry_name = QObject::tr("Plastic Wrap");
        entry_tooltip = entry_name;
        if (const auto *plastic =
                std::get_if<PlasticWrapSmartFilter>(&entry.parameters);
            plastic != nullptr) {
          entry_tooltip +=
              QObject::tr(" (Highlight %1, Detail %2, Smoothness %3)")
                  .arg(plastic->highlight_strength)
                  .arg(plastic->detail)
                  .arg(plastic->smoothness);
        }
      } else if (entry.kind == SmartFilterKind::Mosaic) {
        entry_name = QObject::tr("Mosaic");
        entry_tooltip = entry_name;
        if (const auto *mosaic =
                std::get_if<MosaicSmartFilter>(&entry.parameters);
            mosaic != nullptr) {
          entry_tooltip += QObject::tr(" (Cell Size %1 px)")
                               .arg(mosaic->cell_size_pixels);
        }
      } else if (entry.kind == SmartFilterKind::Emboss) {
        entry_name = QObject::tr("Emboss");
        entry_tooltip = entry_name;
        if (const auto *emboss =
                std::get_if<EmbossSmartFilter>(&entry.parameters);
            emboss != nullptr) {
          entry_tooltip +=
              QObject::tr(" (Angle %1 degrees, Height %2 px, Amount %3%)")
                  .arg(emboss->angle_degrees)
                  .arg(emboss->height_pixels)
                  .arg(emboss->amount_percent);
        }
      } else if (entry.kind == SmartFilterKind::BoxBlur) {
        entry_name = QObject::tr("Box Blur");
        entry_tooltip = entry_name;
        if (const auto *box =
                std::get_if<BoxBlurSmartFilter>(&entry.parameters);
            box != nullptr) {
          auto radius = QString::number(box->radius_pixels, 'f', 2);
          while (radius.endsWith(QLatin1Char('0'))) {
            radius.chop(1);
          }
          if (radius.endsWith(QLatin1Char('.'))) {
            radius.chop(1);
          }
          entry_tooltip += QObject::tr(" (%1 px)").arg(radius);
        }
      } else if (entry.kind == SmartFilterKind::RadialBlur) {
        entry_name = QObject::tr("Radial Blur");
        entry_tooltip = entry_name;
        if (const auto *radial =
                std::get_if<RadialBlurSmartFilter>(&entry.parameters);
            radial != nullptr) {
          const auto quality =
              radial->quality == RadialBlurQuality::Draft
                  ? QObject::tr("Draft")
                  : (radial->quality == RadialBlurQuality::Good
                         ? QObject::tr("Good")
                         : QObject::tr("Best"));
          entry_tooltip += (radial->zoom
                                ? QObject::tr(" (Amount %1, Zoom, %2 quality)")
                                : QObject::tr(" (Amount %1, Spin, %2 quality)"))
                               .arg(radial->amount)
                               .arg(quality);
        }
      } else if (entry.kind == SmartFilterKind::AddNoise) {
        entry_name = QObject::tr("Add Noise");
        entry_tooltip = entry_name;
        if (const auto *noise =
                std::get_if<AddNoiseSmartFilter>(&entry.parameters);
            noise != nullptr) {
          auto amount = QString::number(noise->amount_percent, 'f', 2);
          while (amount.endsWith(QLatin1Char('0'))) {
            amount.chop(1);
          }
          if (amount.endsWith(QLatin1Char('.'))) {
            amount.chop(1);
          }
          entry_tooltip += QObject::tr(" (%1%, %2%3)")
                               .arg(amount)
                               .arg(noise->gaussian ? QObject::tr("Gaussian")
                                                    : QObject::tr("Uniform"))
                               .arg(noise->monochromatic
                                        ? QObject::tr(", Monochromatic")
                                        : QString());
        }
      } else if (const auto *table = smart_filter_table_spec(entry.kind);
                 table != nullptr) {
        entry_name = table_smart_filter_display_name(*table);
        entry_tooltip = entry_name;
        if (const auto *values =
                std::get_if<TableSmartFilter>(&entry.parameters);
            values != nullptr) {
          entry_tooltip += table_smart_filter_tooltip_details(*table, *values);
        }
      } else if (const auto* schema = find_smart_filter_schema(entry.kind);
                 schema != nullptr) {
        entry_name = translate_data_text(schema->display_name);
        entry_tooltip = entry_name;
        if (const auto* settings = std::get_if<SchemaSmartFilter>(&entry.parameters);
            settings != nullptr) {
          entry_tooltip += smart_filter_schema_summary(*schema, *settings);
        }
      } else if (const auto *adjustment =
                     std::get_if<AdjustmentSmartFilter>(&entry.parameters);
                 entry.kind == SmartFilterKind::Adjustment &&
                 adjustment != nullptr) {
        entry_name = localized_adjustment_display_name(adjustment->settings.kind);
        entry_tooltip = entry_name;
      } else if (const auto *gallery =
                     std::get_if<FilterGallerySmartFilter>(&entry.parameters);
                 entry.kind == SmartFilterKind::FilterGallery &&
                 gallery != nullptr) {
        entry_name = QObject::tr("Filter Gallery");
        entry_tooltip = entry_name;
        for (const auto &effect : gallery->effects) {
          if (const auto *plastic =
                  std::get_if<PlasticWrapSmartFilter>(&effect.settings);
              plastic != nullptr) {
            entry_tooltip += QStringLiteral("\n") + QObject::tr("Plastic Wrap") +
                             QObject::tr(" (Highlight %1, Detail %2, Smoothness %3)")
                                 .arg(plastic->highlight_strength)
                                 .arg(plastic->detail)
                                 .arg(plastic->smoothness);
          }
        }
      } else if (const auto *sharpen =
                     std::get_if<SmartSharpenSmartFilter>(&entry.parameters);
                 entry.kind == SmartFilterKind::SmartSharpen &&
                 sharpen != nullptr) {
        entry_name = QObject::tr("Smart Sharpen");
        auto radius = QString::number(sharpen->radius_pixels, 'f', 2);
        while (radius.endsWith(QLatin1Char('0'))) {
          radius.chop(1);
        }
        if (radius.endsWith(QLatin1Char('.'))) {
          radius.chop(1);
        }
        entry_tooltip = entry_name +
                        QObject::tr(" (Amount %1%, Radius %2 px, Legacy)")
                            .arg(QString::number(sharpen->amount_percent, 'g', 6))
                            .arg(radius);
      } else if (const auto classic_name =
                     parameterless_smart_filter_display_name(entry.kind);
                 !classic_name.isEmpty()) {
        entry_name = classic_name;
        entry_tooltip = entry_name;
      } else if (!entry.native_name.empty()) {
        entry_name = QString::fromStdString(entry.native_name);
        entry_tooltip = entry_name;
      } else {
        entry_name = QObject::tr("Unsupported Smart Filter");
        entry_tooltip = entry_name;
      }
      auto* entry_label = new LayerRowElidingLabel(entry_name, entry_row);
      entry_label->setObjectName(QStringLiteral("layerSmartFilterEntryLabel"));
      entry_label->setProperty("smartFilterExecutionIndex",
                               QVariant::fromValue<qulonglong>(
                                   static_cast<qulonglong>(execution_index)));
      entry_label->setEnabled(ancestors_visible && layer.visible() && entry.enabled &&
                              smart_filters->enabled);
      entry_label->setToolTip(stack_changeable ? entry_tooltip : preservation_tooltip);
      if (list_parent != nullptr) {
        entry_label->installEventFilter(list_parent);
      }
      entry_layout->addWidget(entry_label, 1, Qt::AlignVCenter);

      auto* edit_button = new QToolButton(entry_row);
      edit_button->setObjectName(QStringLiteral("layerSmartFilterEditButton"));
      edit_button->setProperty("smartFilterExecutionIndex",
                               QVariant::fromValue<qulonglong>(
                                   static_cast<qulonglong>(execution_index)));
      edit_button->setIcon(simple_icon(QStringLiteral("RN")));
      edit_button->setIconSize(QSize(15, 15));
      edit_button->setFixedSize(20, 20);
      edit_button->setFocusPolicy(Qt::NoFocus);
      set_themed_style(*edit_button, nested_button_style);
      edit_button->setToolTip(controls_supported && entry_modeled ? QObject::tr("Edit Smart Filter")
                              : !stack_changeable                 ? preservation_tooltip
                              : !entry_modeled                    ? smart_filter_unmodeled_settings_message()
                                                                  : smart_filter_unmodeled_stack_settings_message());
      edit_button->setEnabled(controls_supported && entry_modeled && ancestors_visible);
      if (list_parent != nullptr) {
        edit_button->installEventFilter(list_parent);
      }
      QObject::connect(edit_button, &QToolButton::clicked, row,
                       [parent, id = layer.id(), execution_index,
                        edit_smart_filter] {
        if (edit_smart_filter) {
          QTimer::singleShot(0, parent, [id, execution_index, edit_smart_filter] {
            edit_smart_filter(id, execution_index);
          });
        }
      });
      entry_layout->addWidget(edit_button, 0, Qt::AlignVCenter);

      auto* more_button = new QToolButton(entry_row);
      more_button->setObjectName(QStringLiteral("layerSmartFilterMoreButton"));
      more_button->setProperty("smartFilterExecutionIndex",
                               QVariant::fromValue<qulonglong>(
                                   static_cast<qulonglong>(execution_index)));
      more_button->setText(QString::fromUtf8("\xE2\x8B\xAF"));
      auto more_font = more_button->font();
      more_font.setBold(true);
      more_font.setPointSize(std::max(11, more_font.pointSize()));
      more_button->setFont(more_font);
      more_button->setFixedSize(20, 20);
      more_button->setFocusPolicy(Qt::NoFocus);
      set_themed_style(*more_button,
                       nested_button_style +
                           QStringLiteral(" QToolButton::menu-indicator { image: none; width: 0px; }"));
      // Deleting one filter is allowed when Patchy renders the rest (or it is the last one).
      auto without_entry = *smart_filters;
      without_entry.entries.erase(without_entry.entries.begin() +
                                  static_cast<std::ptrdiff_t>(execution_index));
      const bool delete_allowed =
          stack_changeable && (without_entry.entries.empty() || renders(without_entry));
      more_button->setToolTip(controls_supported || delete_allowed
                                  ? QObject::tr("Smart Filter actions")
                                  : stack_changeable ? smart_filter_unmodeled_left_after_delete_message()
                                                     : preservation_tooltip);
      more_button->setEnabled((controls_supported || delete_allowed) && ancestors_visible);
      more_button->setPopupMode(QToolButton::InstantPopup);
      if (list_parent != nullptr) {
        more_button->installEventFilter(list_parent);
      }

      auto* action_menu = new QMenu(more_button);
      action_menu->setToolTipsVisible(true);
      more_button->setMenu(action_menu);
      const auto configure_action = [&](QAction* action,
                                        const QString& object_name) {
        action->setObjectName(object_name);
        action->setProperty(
            "smartFilterExecutionIndex",
            QVariant::fromValue<qulonglong>(
                static_cast<qulonglong>(execution_index)));
      };

      // Blending (mode + opacity) lives in the entry's settings dialog, so
      // the More menu carries only the stack-management actions.
      auto* duplicate_action =
          action_menu->addAction(QObject::tr("Duplicate Smart Filter"));
      configure_action(duplicate_action,
                       QStringLiteral("layerSmartFilterDuplicateAction"));
      duplicate_action->setEnabled(controls_supported && entry_modeled && ancestors_visible);
      QObject::connect(
          duplicate_action, &QAction::triggered, row,
          [parent, id = layer.id(), execution_index,
           duplicate_smart_filter] {
            if (duplicate_smart_filter) {
              QTimer::singleShot(
                  0, parent,
                  [id, execution_index, duplicate_smart_filter] {
                    duplicate_smart_filter(id, execution_index);
                  });
            }
          });

      auto* move_up_action =
          action_menu->addAction(QObject::tr("Move Smart Filter up"));
      configure_action(move_up_action,
                       QStringLiteral("layerSmartFilterMoveUpAction"));
      move_up_action->setEnabled(
          controls_supported && ancestors_visible &&
          execution_index + 1U < smart_filters->entries.size());
      QObject::connect(
          move_up_action, &QAction::triggered, row,
          [parent, id = layer.id(), execution_index, move_smart_filter] {
            if (move_smart_filter) {
              QTimer::singleShot(0, parent,
                                 [id, execution_index, move_smart_filter] {
                move_smart_filter(id, execution_index, -1);
              });
            }
          });

      auto* move_down_action =
          action_menu->addAction(QObject::tr("Move Smart Filter down"));
      configure_action(move_down_action,
                       QStringLiteral("layerSmartFilterMoveDownAction"));
      move_down_action->setEnabled(controls_supported && ancestors_visible &&
                                   execution_index > 0U);
      QObject::connect(
          move_down_action, &QAction::triggered, row,
          [parent, id = layer.id(), execution_index, move_smart_filter] {
            if (move_smart_filter) {
              QTimer::singleShot(0, parent,
                                 [id, execution_index, move_smart_filter] {
                move_smart_filter(id, execution_index, 1);
              });
            }
          });

      action_menu->addSeparator();
      auto* delete_action =
          action_menu->addAction(QObject::tr("Delete Smart Filter"));
      configure_action(delete_action,
                       QStringLiteral("layerSmartFilterDeleteAction"));
      delete_action->setEnabled(delete_allowed && ancestors_visible);
      if (!delete_allowed && stack_changeable) {
        delete_action->setToolTip(smart_filter_unmodeled_left_after_delete_message());
      }
      QObject::connect(delete_action, &QAction::triggered, row,
                       [parent, id = layer.id(), execution_index,
                        delete_smart_filter] {
        if (delete_smart_filter) {
          QTimer::singleShot(0, parent,
                             [id, execution_index, delete_smart_filter] {
            delete_smart_filter(id, execution_index);
          });
        }
      });
      entry_layout->addWidget(more_button, 0, Qt::AlignVCenter);
    }
  }
  if (const auto effect_rows = layer_effect_rows(layer.layer_style()); !effect_rows.empty()) {
    // The layer's effects as rows (GitHub issue 256): a "Layer Styles" header with a disclosure
    // arrow (closed by default, remembered per session) and the master "effects visible" eye
    // (Photoshop's masterFXSwitch), then, when open, one row per effect in the Layer Style
    // dialog's order, each with its own eye, an Edit pencil (or a double-click) that opens the
    // dialog on that effect, and a right-click menu. A locked layer keeps the rows read-only.
    const auto& style = layer.layer_style();
    constexpr QSize kEffectMarkSize(16, 16);
    const bool effects_editable = (effective_lock_flags & kLayerLockAll) != kLayerLockAll;
    const auto locked_tooltip = QObject::tr("The layer is locked, so its layer styles cannot be changed here.");
    const auto row_tooltip = effects_editable ? QString() : locked_tooltip;
    const bool layer_shown = ancestors_visible && layer.visible();
    const bool master_on = style.effects_visible;

    auto [effects_header, effects_header_layout] =
        make_nested_row(QStringLiteral("layerEffectsRow"), 0, row_tooltip);
    auto* effects_disclosure = new QToolButton(effects_header);
    effects_disclosure->setObjectName(QStringLiteral("layerEffectsDisclosureButton"));
    effects_disclosure->setCheckable(true);
    effects_disclosure->setChecked(effects_expanded);
    effects_disclosure->setArrowType(effects_expanded ? Qt::DownArrow : Qt::RightArrow);
    effects_disclosure->setToolButtonStyle(Qt::ToolButtonIconOnly);
    effects_disclosure->setFixedSize(kLayerDisclosureSlotWidth, kLayerFolderDisclosureHeight);
    effects_disclosure->setFocusPolicy(Qt::NoFocus);
    effects_disclosure->setToolTip(effects_expanded ? QObject::tr("Collapse the layer style rows")
                                                    : QObject::tr("Expand the layer style rows"));
    if (list_parent != nullptr) {
      effects_disclosure->installEventFilter(list_parent);
    }
    QObject::connect(effects_disclosure, &QToolButton::clicked, row,
                     [parent, id = layer.id(), toggle_effects_expanded] {
      if (toggle_effects_expanded) {
        // Deferred: the toggle rebuilds the rows, deleting this button.
        QTimer::singleShot(0, parent, [id, toggle_effects_expanded] { toggle_effects_expanded(id); });
      }
    });
    effects_header_layout->addWidget(effects_disclosure, 0, Qt::AlignVCenter);
    auto* effects_visibility = new QToolButton(effects_header);
    effects_visibility->setObjectName(QStringLiteral("layerEffectsVisibilityButton"));
    configure_nested_visibility_button(effects_visibility, master_on,
                                       QObject::tr("Layer styles visible. Click to hide them all."),
                                       QObject::tr("Layer styles hidden. Click to show them."), effects_editable,
                                       locked_tooltip);
    QObject::connect(effects_visibility, &QToolButton::toggled, row,
                     [parent, id = layer.id(), effects_visibility, set_layer_effects_visible](bool checked) {
      effects_visibility->setIcon(simple_icon(checked ? QStringLiteral("eye") : QStringLiteral("eyeOff"),
                                              checked ? theme().layer_eye_on : theme().layer_eye_off));
      effects_visibility->setToolTip(checked ? QObject::tr("Layer styles visible. Click to hide them all.")
                                             : QObject::tr("Layer styles hidden. Click to show them."));
      if (set_layer_effects_visible) {
        // Deferred: the handler rebuilds the layer rows, deleting this button.
        QTimer::singleShot(0, parent, [id, checked, set_layer_effects_visible] {
          set_layer_effects_visible(id, checked);
        });
      }
    });
    effects_header_layout->addWidget(effects_visibility, 0, Qt::AlignVCenter);
    // The fx art of the row badge and the footer button, in the slot the effect rows give
    // their marks (GitHub issue 803), so each effect's name stays under "Layer Styles".
    auto* effects_mark = new IconMark(simple_icon(QStringLiteral("badge-fx")), kEffectMarkSize, effects_header);
    effects_mark->setObjectName(QStringLiteral("layerEffectsIcon"));
    effects_mark->setEnabled(layer_shown && master_on);
    effects_header_layout->addWidget(effects_mark, 0, Qt::AlignVCenter);
    auto* effects_label = new LayerRowElidingLabel(QObject::tr("Layer Styles"), effects_header);
    effects_label->setObjectName(QStringLiteral("layerEffectsLabel"));
    auto effects_font = effects_label->font();
    effects_font.setBold(true);
    effects_label->setFont(effects_font);
    effects_label->setEnabled(layer_shown && master_on);
    if (list_parent != nullptr) {
      effects_label->installEventFilter(list_parent);
    }
    effects_header_layout->addWidget(effects_label, 1, Qt::AlignVCenter);

    // With the master eye off, each effect's eye keeps showing its own state but drawn
    // dimmed (a theme role, both schemes): clicking it still flips that effect's flag.
    const auto effect_eye_color = [master_on](bool on) {
      return !master_on ? theme().text_disabled : on ? theme().layer_eye_on : theme().layer_eye_off;
    };
    const auto effect_eye_tooltip = [master_on](bool on) {
      if (!master_on) {
        return on ? QObject::tr("Effect on, but the layer styles are hidden. Click to turn it off.")
                  : QObject::tr("Effect off, and the layer styles are hidden. Click to turn it on.");
      }
      return on ? QObject::tr("Effect visible. Click to hide.") : QObject::tr("Effect hidden. Click to show.");
    };
    // Each effect's eye sits under the header's eye, past its disclosure arrow (kNestedEyeIndent).
    for (const auto& effect_row : effects_expanded ? effect_rows : std::vector<LayerEffectRow>{}) {
      auto [entry_row, entry_layout] =
          make_nested_row(QStringLiteral("layerEffectEntryRow"), kNestedEyeIndent, row_tooltip);
      entry_row->setProperty("layerEffectKind", static_cast<int>(effect_row.effect));
      entry_row->setProperty("layerEffectIndex",
                             QVariant::fromValue<qulonglong>(static_cast<qulonglong>(effect_row.index)));

      auto* entry_visibility = new QToolButton(entry_row);
      entry_visibility->setObjectName(QStringLiteral("layerEffectVisibilityButton"));
      configure_nested_visibility_button(entry_visibility, effect_row.enabled, effect_eye_tooltip(true),
                                         effect_eye_tooltip(false), effects_editable, locked_tooltip);
      entry_visibility->setIcon(simple_icon(effect_row.enabled ? QStringLiteral("eye") : QStringLiteral("eyeOff"),
                                            effect_eye_color(effect_row.enabled)));
      entry_visibility->setProperty("layerEffectEyeDimmed", !master_on);
      QObject::connect(entry_visibility, &QToolButton::toggled, row,
                       [parent, id = layer.id(), effect = effect_row.effect, index = effect_row.index,
                        entry_visibility, set_layer_effect_enabled, effect_eye_color,
                        effect_eye_tooltip](bool checked) {
        entry_visibility->setIcon(simple_icon(checked ? QStringLiteral("eye") : QStringLiteral("eyeOff"),
                                              effect_eye_color(checked)));
        entry_visibility->setToolTip(effect_eye_tooltip(checked));
        if (set_layer_effect_enabled) {
          QTimer::singleShot(0, parent, [id, effect, index, checked, set_layer_effect_enabled] {
            set_layer_effect_enabled(id, effect, index, checked);
          });
        }
      });
      entry_layout->addWidget(entry_visibility, 0, Qt::AlignVCenter);

      // The effect's mark, the one the Layer Styles menu and the dialog show (GitHub issue
      // 803), dimmed with the name. It paints from theme roles, so the rows need no rebuild
      // on a theme change.
      auto* entry_mark = new IconMark(layer_style_effect_menu_icon(effect_row.effect), kEffectMarkSize, entry_row);
      entry_mark->setObjectName(QStringLiteral("layerEffectEntryIcon"));
      entry_mark->setEnabled(layer_shown && effect_row.enabled && master_on);
      entry_layout->addWidget(entry_mark, 0, Qt::AlignVCenter);

      auto* entry_label = new LayerRowElidingLabel(layer_effect_display_name(effect_row.effect), entry_row);
      entry_label->setObjectName(QStringLiteral("layerEffectEntryLabel"));
      entry_label->setEnabled(layer_shown && effect_row.enabled && master_on);
      entry_label->setToolTip(effects_editable ? QObject::tr("Double-click to edit this effect in the Layer "
                                                             "Style dialog; right-click for its menu.")
                                               : locked_tooltip);
      if (list_parent != nullptr) {
        entry_label->installEventFilter(list_parent);
      }
      entry_layout->addWidget(entry_label, 1, Qt::AlignVCenter);

      auto* edit_button = new QToolButton(entry_row);
      edit_button->setObjectName(QStringLiteral("layerEffectEditButton"));
      edit_button->setIcon(simple_icon(QStringLiteral("RN")));
      edit_button->setIconSize(QSize(15, 15));
      edit_button->setFixedSize(20, 20);
      edit_button->setFocusPolicy(Qt::NoFocus);
      set_themed_style(*edit_button, nested_button_style);
      edit_button->setToolTip(effects_editable ? QObject::tr("Edit this effect in the Layer Style dialog")
                                               : locked_tooltip);
      edit_button->setEnabled(effects_editable && ancestors_visible);
      if (list_parent != nullptr) {
        edit_button->installEventFilter(list_parent);
      }
      QObject::connect(edit_button, &QToolButton::clicked, row,
                       [parent, id = layer.id(), effect = effect_row.effect, index = effect_row.index,
                        edit_layer_effect] {
        if (edit_layer_effect) {
          QTimer::singleShot(0, parent, [id, effect, index, edit_layer_effect] {
            edit_layer_effect(id, effect, index);
          });
        }
      });
      entry_layout->addWidget(edit_button, 0, Qt::AlignVCenter);
    }
  }
  // Hover moves must reach the list's event filter for the Alt-hover clip
  // boundary cursor; untracked children would swallow them.
  row->setMouseTracking(true);
  for (auto* child : row->findChildren<QWidget*>()) {
    child->setMouseTracking(true);
  }
  return row;
}

// Names a footer button's drop action while a layer drag is over it (local-033). A child
// of the window, not a QToolTip: the tip is a top-level window of its own, and with a large
// pointer Qt puts a one-line tip beside the point instead of below it, over the next
// button. A drag crossing that window left Patchy (no-drop cursor, highlight gone) until
// the tip closed. This one is drawn inside the window and lets the drag pass through it.
class LayerDropHint final : public QWidget {
public:
  explicit LayerDropHint(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("layerDropHint"));
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setFocusPolicy(Qt::NoFocus);
    hide();
  }

  void set_text(const QString& text) {
    ensurePolished();
    if (text_ == text && !size().isEmpty()) {
      return;
    }
    text_ = text;
    setAccessibleName(text_);
    const auto metrics = fontMetrics();
    resize(metrics.horizontalAdvance(text_) + 2 * kPaddingX, metrics.height() + 2 * kPaddingY);
    update();
  }

protected:
  void paintEvent(QPaintEvent* /*event*/) override {
    QPainter painter(this);
    // The menu colors, so the hint stands off the list rows it overlaps.
    painter.fillRect(rect(), theme().menu_bg);
    painter.setPen(QPen(theme().menu_border, 1));
    painter.drawRect(rect().adjusted(0, 0, -1, -1));
    painter.setPen(theme().text_primary);
    painter.drawText(rect(), Qt::AlignCenter, text_);
  }

private:
  static constexpr int kPaddingX = 6;
  static constexpr int kPaddingY = 3;
  QString text_;
};

}  // namespace

QIcon adjustment_kind_menu_icon(AdjustmentKind kind) {
  // The part of the thumbnail's 28 px glyph area that holds the symbol, so the symbol is drawn
  // larger than a whole tile scaled down to a menu icon would show it.
  constexpr QRectF kShown(3.0, 3.5, 22.0, 22.0);
  return themed_glyph_icon(QStringLiteral("adjustment-layer-%1").arg(static_cast<int>(kind)), kShown.width(),
                           &ThemePalette::icon_ink, [kind, kShown](QPainter& painter, const QColor&) {
                             AdjustmentSettings settings;
                             settings.kind = kind;
                             if (kind == AdjustmentKind::Curves) {
                               // A straight default line says little at this size.
                               settings.curves.rgb = {{0, 0}, {72, 44}, {184, 212}, {255, 255}};
                             }
                             QPainterPath tile;
                             tile.addRoundedRect(QRectF(QPointF(0.0, 0.0), kShown.size()), 3.0, 3.0);
                             painter.setClipPath(tile, Qt::IntersectClip);
                             painter.translate(-kShown.topLeft());
                             draw_adjustment_thumbnail_background(painter, 28);
                             draw_adjustment_kind_thumbnail_symbol(painter, settings,
                                                                   adjustment_kind_thumbnail_accent(kind));
                           });
}

void MainWindow::show_layer_drop_hint(QWidget* button) {
  auto* host = button != nullptr ? button->window() : nullptr;
  if (host == nullptr) {
    return;
  }
  if (layer_drop_hint_ != nullptr && layer_drop_hint_->parentWidget() != host) {
    layer_drop_hint_->hide();
    layer_drop_hint_->deleteLater();
    layer_drop_hint_.clear();
  }
  if (layer_drop_hint_ == nullptr) {
    layer_drop_hint_ = new LayerDropHint(host);
  }
  auto* hint = static_cast<LayerDropHint*>(layer_drop_hint_.data());
  // What the drop does, which for New Layer is a duplicate, not the button's click tooltip.
  const auto action = button->property("layerDropAction").toString();
  hint->set_text(action == QStringLiteral("delete")   ? tr("Delete Layer")
                 : action == QStringLiteral("folder") ? tr("New Folder")
                                                      : tr("Duplicate Layer"));
  // Above the button, clear of the pointer; below it only when the window has no room above.
  constexpr int kGap = 4;
  const QRect button_rect(button->mapTo(host, QPoint(0, 0)), button->size());
  const auto x = std::clamp(button_rect.center().x() - hint->width() / 2, 0,
                            std::max(0, host->width() - hint->width()));
  auto y = button_rect.top() - kGap - hint->height();
  if (y < 0) {
    y = button_rect.bottom() + 1 + kGap;
  }
  hint->move(x, y);
  hint->raise();
  hint->show();
}

void MainWindow::hide_layer_drop_hint() {
  if (layer_drop_hint_ != nullptr) {
    layer_drop_hint_->hide();
  }
}

bool MainWindow::handle_layer_action_button_drag_event(QObject* watched, QEvent* event) {
  auto* button = qobject_cast<QWidget*>(watched);
  if (button == nullptr || !button->property("layerDropAction").isValid()) {
    return false;
  }

  if (preview_dialog_edit_locked()) {
    hide_layer_drop_hint();
    if (auto* drop_event = dynamic_cast<QDropEvent*>(event); drop_event != nullptr) {
      // Color drags (the color picker's swatch drag-and-drop) never touch the
      // document; let them through the lock so e.g. a layer-style picker's
      // custom slots stay droppable. Layer and file drags stay blocked.
      if (drop_event->mimeData() != nullptr && drop_event->mimeData()->hasColor()) {
        return false;
      }
      drop_event->ignore();
    }
    return event != nullptr && (event->type() == QEvent::DragEnter || event->type() == QEvent::DragMove ||
                                event->type() == QEvent::Drop || event->type() == QEvent::DragLeave);
  }

  // Never repolish the button from inside this filter. A style whose polish()
  // installs event filters (KDE's Breeze) moves them ahead of this one, so Qt's
  // filter loop reaches this filter again for the same event; repolishing on
  // every pass never ends (GitHub issue 62: on Wayland a dock drag is a real
  // QDrag, so dragging a panel across these buttons froze Patchy on KDE).
  // Repolish only on a change, one event-loop hop later.
  const auto set_drop_active = [button](bool active) {
    if (button->property("layerDropActive").toBool() == active) {
      return;
    }
    button->setProperty("layerDropActive", active);
    QTimer::singleShot(0, button, [button] {
      button->style()->unpolish(button);
      button->style()->polish(button);
      button->update();
    });
  };

  if (event->type() == QEvent::DragLeave) {
    set_drop_active(false);
    hide_layer_drop_hint();
    event->accept();
    return true;
  }

  if (event->type() != QEvent::DragEnter && event->type() != QEvent::DragMove && event->type() != QEvent::Drop) {
    return false;
  }

  auto* drop_event = static_cast<QDropEvent*>(event);
  if (event->type() == QEvent::DragMove && button->property("layerDropActive").toBool()) {
    // The enter already read the layers and showed the hint: a move only answers.
    drop_event->setDropAction(Qt::MoveAction);
    drop_event->accept();
    return true;
  }
  auto ids = layer_ids_from_mime_data(drop_event->mimeData());
  if (ids.empty()) {
    set_drop_active(false);
    hide_layer_drop_hint();
    return false;
  }

  drop_event->setDropAction(Qt::MoveAction);
  drop_event->accept();
  if (event->type() == QEvent::Drop) {
    set_drop_active(false);
    hide_layer_drop_hint();
    if (button->property("layerDropAction").toString() == QStringLiteral("delete")) {
      delete_layers(std::move(ids));
    } else if (button->property("layerDropAction").toString() == QStringLiteral("folder")) {
      create_layer_folder_from_layers(std::move(ids));
    } else {
      duplicate_layers(std::move(ids));
    }
  } else {
    set_drop_active(true);
    show_layer_drop_hint(button);
  }
  return true;
}

bool MainWindow::handle_cross_document_layer_drag_event(QObject* watched, QEvent* event) {
  if (event == nullptr || document_tabs_ == nullptr || shutting_down_) {
    return false;
  }
  const auto type = event->type();
  if (type != QEvent::DragEnter && type != QEvent::DragMove && type != QEvent::DragLeave && type != QEvent::Drop) {
    return false;
  }
  // The document under the pointer: a session canvas (tab page or float) or a
  // document tab. Anything else keeps its existing handlers.
  auto* canvas = qobject_cast<CanvasWidget*>(watched);
  auto* tab_bar = document_tabs_->tabBar();
  const bool on_tab_bar = canvas == nullptr && tab_bar != nullptr && watched == tab_bar;
  if (canvas == nullptr && !on_tab_bar) {
    return false;
  }
  if (type == QEvent::DragLeave) {
    if (on_tab_bar) {
      hide_tab_strip_highlight();
    }
    return false;
  }

  auto* drop_event = static_cast<QDropEvent*>(event);
  auto ids = layer_ids_from_mime_data(drop_event->mimeData());
  if (ids.empty()) {
    // File drags and everything else propagate as before.
    if (on_tab_bar) {
      hide_tab_strip_highlight();
    }
    return false;
  }

  const auto position = drop_event->position().toPoint();
  int tab_index = -1;
  DocumentSession* target = nullptr;
  if (canvas != nullptr) {
    target = session_for_canvas(canvas);
  } else {
    tab_index = tab_bar->tabAt(position);
    if (tab_index >= 0) {
      target = session_for_canvas(dynamic_cast<CanvasWidget*>(document_tabs_->widget(tab_index)));
    }
  }
  // Layer ids restart per document: only a drag stamped with a session of this
  // process resolves. A drag over its own document, a gap between tabs, or the
  // preview-dialog edit lock refuses the drop (no drop cursor), and refusing
  // here keeps the file-drop handlers from ever seeing a layer drag.
  const auto source_token = layer_drag_source_session_from_mime_data(drop_event->mimeData());
  auto* source = source_token.has_value() ? session_with_id(*source_token) : nullptr;
  const bool locked = preview_dialog_edit_locked();
  if (target == nullptr || source == nullptr || source == target || locked) {
    if (on_tab_bar) {
      hide_tab_strip_highlight();
    }
    if (type == QEvent::Drop && locked && target != nullptr && source != nullptr && source != target) {
      show_preview_dialog_edit_lock_message();
    }
    drop_event->ignore();
    return true;
  }

  drop_event->setDropAction(Qt::CopyAction);
  drop_event->accept();
  if (type != QEvent::Drop) {
    if (on_tab_bar) {
      const auto tab_rect = tab_bar->tabRect(tab_index);
      show_tab_strip_highlight(QRect(document_tabs_->mapFrom(tab_bar, tab_rect.topLeft()), tab_rect.size()));
    }
    return true;
  }
  if (on_tab_bar) {
    hide_tab_strip_highlight();
  }

  // Return from the drop before touching any document: the source panel's
  // QDrag::exec is still on the stack and the copy rebuilds its rows. Own
  // every value the deferred call needs; never the event or its mime data.
  CrossDocumentLayerPlacement placement;
  if (canvas != nullptr && (drop_event->modifiers() & Qt::ShiftModifier) == 0) {
    placement.drop_document_point = canvas->document_point_for_widget_position(position);
  } else {
    placement.keep_source_position = true;
  }
  const auto source_id = source->session_id;
  const auto target_id = target->session_id;
  QTimer::singleShot(0, this, [this, source_id, ids = std::move(ids), target_id, placement] {
    if (!shutting_down_) {
      duplicate_layers_to_session(source_id, ids, target_id, placement);
    }
  });
  return true;
}

void MainWindow::handle_layer_drop() {
  auto* list = dynamic_cast<LayerListWidget*>(layer_list_);
  // Every request leaves the list up front, so the lock branch cannot leave a
  // stale one behind for the next drop.
  std::optional<LayerListWidget::LayerFileDropRequest> file_request;
  std::optional<LayerDropRequest> request;
  std::optional<LayerListWidget::LayerMaskDropRequest> mask_request;
  if (list != nullptr) {
    file_request = list->take_file_drop_request();
    request = list->take_drop_request();
    mask_request = list->take_mask_drop_request();
  }
  if (preview_dialog_edit_locked()) {
    show_preview_dialog_edit_lock_message();
    refresh_layer_list();
    return;
  }
  if (file_request.has_value()) {
    // OS files dropped on the panel: Files as Layers at the drop position, or
    // plain opens when no document is there to receive them. The list already
    // deferred this past the native drop call.
    if (shutting_down_ || !isVisible()) {
      return;
    }
    if (!has_active_document()) {
      begin_open_batch();
      const auto open_batch = qScopeGuard([this] { end_open_batch(); });
      for (const auto& path : file_request->paths) {
        open_document_path(path);
      }
      return;
    }
    add_files_as_layers_interactive(file_request->paths,
                                    LayerInsertionTarget{file_request->target_layer_id, file_request->position},
                                    tr("Files as Layers"));
    return;
  }
  if (list == nullptr) {
    reorder_layers_from_list();
    return;
  }
  if (mask_request.has_value()) {
    fill_layer_mask_from_layer(mask_request->source_layer_id, mask_request->mask_layer_id);
    return;
  }

  if (!request.has_value()) {
    reorder_layers_from_list();
    return;
  }

  auto& doc = document();
  if (request->copy) {
    duplicate_layers_for_drop(*request);
    return;
  }
  auto trial_layers = doc.layers();
  const auto before_signature = layer_tree_signature(doc.layers());
  if (!move_layers_for_drop(trial_layers, *request) || layer_tree_signature(trial_layers) == before_signature ||
      refuse_background_stack_change(trial_layers)) {
    refresh_layer_list();
    return;
  }

  push_undo_snapshot(tr("Reorder layers"));
  doc.layers() = std::move(trial_layers);
  if (request->position == LayerDropPosition::OnItem && request->target_layer_id.has_value()) {
    if (const auto* target = doc.find_layer(*request->target_layer_id);
        target != nullptr && target->kind() == LayerKind::Group) {
      session().collapsed_layer_groups.erase(*request->target_layer_id);
    }
  }
  refresh_layer_list();
  refresh_layer_controls();
  canvas_->document_changed();
  statusBar()->showMessage(tr("Reordered layers"));
}

void MainWindow::duplicate_layers_for_drop(const LayerDropRequest& request) {
  // Alt-drop: Photoshop duplicates the dragged layers at the drop position and
  // leaves the originals in place. Clone each root directly above its source,
  // then run the ordinary drop move on the CLONES; the originals never move.
  auto& doc = document();
  const auto root_ids = root_drop_layer_ids(std::as_const(doc).layers(), request.layer_ids_top_to_bottom);
  const auto caches_available = std::all_of(root_ids.begin(), root_ids.end(), [&](LayerId id) {
    const auto* source = std::as_const(doc).find_layer(id);
    return source == nullptr || smart_filter_records_available_for_clone(*source, doc.metadata().smart_filter_effects);
  });
  if (root_ids.empty() || !caches_available) {
    if (!caches_available) {
      show_status_error(tr("Smart Filter cache data could not be duplicated safely"));
    }
    refresh_layer_list();
    return;
  }

  push_undo_snapshot(tr("Duplicate layer"));
  auto trial_layers = doc.layers();
  std::set<std::string> existing_names;
  const auto collect_names = [&existing_names](auto&& self, const std::vector<Layer>& layers) -> void {
    for (const auto& layer : layers) {
      existing_names.insert(layer.name());
      self(self, layer.children());
    }
  };
  collect_names(collect_names, std::as_const(trial_layers));
  std::vector<LayerId> clone_ids_top_to_bottom;
  clone_ids_top_to_bottom.reserve(root_ids.size());
  for (const auto id : root_ids) {
    const auto* source = find_layer_in_tree(std::as_const(trial_layers), id);
    if (source == nullptr) {
      continue;
    }
    auto clone = clone_layer_tree_with_document_ids(doc, *source);
    if (!clone.has_value()) {
      undo();
      show_status_error(tr("Smart Filter cache data could not be duplicated safely"));
      return;
    }
    clear_background_locks_if_copy_of_background(*clone, id, std::as_const(doc).layers(), doc.width(), doc.height());
    clone->set_name(next_duplicate_name(source->name(), existing_names));
    existing_names.insert(clone->name());
    const auto clone_id = clone->id();
    auto location = find_layer_location(trial_layers, id);
    if (!location.has_value() || location->siblings == nullptr) {
      continue;
    }
    location->siblings->insert(location->siblings->begin() + static_cast<std::ptrdiff_t>(location->index + 1U),
                               std::move(*clone));
    clone_ids_top_to_bottom.push_back(clone_id);
  }
  LayerDropRequest clone_request = request;
  clone_request.layer_ids_top_to_bottom = clone_ids_top_to_bottom;
  clone_request.copy = false;
  if (clone_ids_top_to_bottom.empty() || !move_layers_for_drop(trial_layers, clone_request) ||
      refuse_background_stack_change(trial_layers)) {
    undo();
    refresh_layer_list();
    return;
  }
  doc.layers() = std::move(trial_layers);
  // Alt-drop copies link to each other, not to their sources (GitHub issue 656).
  separate_copied_link_groups(doc.layers(), clone_ids_top_to_bottom);
  if (request.position == LayerDropPosition::OnItem && request.target_layer_id.has_value()) {
    if (const auto* target = std::as_const(doc).find_layer(*request.target_layer_id);
        target != nullptr && target->kind() == LayerKind::Group) {
      session().collapsed_layer_groups.erase(*request.target_layer_id);
    }
  }
  doc.set_active_layer(clone_ids_top_to_bottom.front());
  refresh_layer_list();
  refresh_layer_controls();
  canvas_->document_changed();
  select_layers_in_layer_list(clone_ids_top_to_bottom, clone_ids_top_to_bottom.front());
  statusBar()->showMessage(tr("Duplicated layers"));
}

void MainWindow::reorder_layers_from_list() {
  if (updating_layer_list_ || layer_list_ == nullptr) {
    return;
  }
  if (preview_dialog_edit_locked()) {
    show_preview_dialog_edit_lock_message();
    refresh_layer_list();
    return;
  }

  auto& layers = document().layers();
  if (layer_list_->count() != static_cast<int>(layers.size())) {
    refresh_layer_list();
    return;
  }

  std::vector<LayerId> top_to_bottom;
  top_to_bottom.reserve(static_cast<std::size_t>(layer_list_->count()));
  std::set<LayerId> seen_ids;
  for (int row = 0; row < layer_list_->count(); ++row) {
    const auto id = static_cast<LayerId>(layer_list_->item(row)->data(kLayerIdRole).toULongLong());
    if (id == 0 || seen_ids.contains(id)) {
      refresh_layer_list();
      return;
    }
    seen_ids.insert(id);
    top_to_bottom.push_back(id);
  }

  std::vector<LayerId> current_top_to_bottom;
  current_top_to_bottom.reserve(layers.size());
  for (auto it = layers.rbegin(); it != layers.rend(); ++it) {
    current_top_to_bottom.push_back(it->id());
  }
  if (top_to_bottom == current_top_to_bottom) {
    return;
  }
  for (const auto id : top_to_bottom) {
    if (std::find_if(layers.begin(), layers.end(), [id](const Layer& layer) { return layer.id() == id; }) ==
        layers.end()) {
      refresh_layer_list();
      return;
    }
  }

  if (const auto* background = document_background_layer();
      background != nullptr && top_to_bottom.back() != background->id()) {
    show_status_error(tr("The Background layer stays at the bottom of the stack"));
    refresh_layer_list();
    return;
  }
  push_undo_snapshot(tr("Reorder layers"));
  auto old_layers = std::move(layers);
  std::vector<Layer> reordered;
  reordered.reserve(old_layers.size());
  for (auto id_it = top_to_bottom.rbegin(); id_it != top_to_bottom.rend(); ++id_it) {
    const auto found = std::find_if(old_layers.begin(), old_layers.end(), [id = *id_it](const Layer& layer) {
      return layer.id() == id;
    });
    if (found == old_layers.end()) {
      layers = std::move(old_layers);
      refresh_layer_list();
      return;
    }
    reordered.push_back(std::move(*found));
    old_layers.erase(found);
  }
  if (!old_layers.empty()) {
    layers = std::move(old_layers);
    refresh_layer_list();
    return;
  }
  layers = std::move(reordered);
  refresh_layer_list();
  refresh_layer_controls();
  canvas_->document_changed();
  statusBar()->showMessage(tr("Reordered layers"));
}

void MainWindow::toggle_layer_folder_expanded(LayerId id, bool include_nested) {
  const auto* layer = document().find_layer(id);
  if (layer == nullptr || layer->kind() != LayerKind::Group) {
    return;
  }

  auto& collapsed_groups = session().collapsed_layer_groups;
  const auto was_collapsed = collapsed_groups.contains(id);
  std::set<LayerId> toggled_ids{id};
  if (include_nested) {
    collect_layer_group_ids(layer->children(), toggled_ids);
  }
  for (const auto toggled_id : toggled_ids) {
    if (was_collapsed) {
      collapsed_groups.erase(toggled_id);
    } else {
      collapsed_groups.insert(toggled_id);
    }
  }

  if (!update_layer_rows_for_folder_toggle()) {
    refresh_layer_list();
  }
  statusBar()->showMessage(include_nested
                               ? (was_collapsed ? tr("Folder and nested folders expanded")
                                                : tr("Folder and nested folders collapsed"))
                               : (was_collapsed ? tr("Folder expanded") : tr("Folder collapsed")));
}

void MainWindow::toggle_all_layer_folders_expanded(LayerId reference_id) {
  const auto* layer = document().find_layer(reference_id);
  if (layer == nullptr || layer->kind() != LayerKind::Group) {
    return;
  }

  // The clicked folder's toggled state becomes every folder's state, so the
  // arrow the user clicked always behaves as its direction promised.
  auto& collapsed_groups = session().collapsed_layer_groups;
  const auto was_collapsed = collapsed_groups.contains(reference_id);
  if (was_collapsed) {
    collapsed_groups.clear();
  } else {
    collect_layer_group_ids(document().layers(), collapsed_groups);
  }

  if (!update_layer_rows_for_folder_toggle()) {
    refresh_layer_list();
  }
  statusBar()->showMessage(was_collapsed ? tr("All folders expanded") : tr("All folders collapsed"));
}

void MainWindow::zoom_canvas_to_layer_content(LayerId id) {
  if (canvas_ == nullptr) {
    return;
  }
  const auto* layer = std::as_const(document()).find_layer(id);
  if (layer == nullptr || layer->kind() == LayerKind::Adjustment) {
    return;
  }
  // The alpha-trimmed extent when one exists (pixel and text layers); groups,
  // vector shapes, and smart objects take their render bounds, which already
  // union a group's descendants.
  auto bounds = move_layer_outline_bounds(*layer);
  if (!bounds.has_value() || bounds->empty()) {
    bounds = layer_render_bounds(*layer);
  }
  if (!bounds.has_value() || bounds->empty()) {
    return;
  }
  auto rect = to_qrect(*bounds);
  if (rect.width() <= 1 && rect.height() <= 1) {
    // zoom_to_document_rect rejects point rects; give a 1px layer a frame.
    rect.adjust(-16, -16, 16, 16);
  }
  canvas_->zoom_to_document_rect(rect);
}

namespace {

QListWidgetItem* layer_row_item(QListWidget& list, LayerId id) {
  for (int row = 0; row < list.count(); ++row) {
    auto* item = list.item(row);
    if (item != nullptr && static_cast<LayerId>(item->data(kLayerIdRole).toULongLong()) == id) {
      return item;
    }
  }
  return nullptr;
}

}  // namespace

namespace {

// Scrolls a layer row into view only when it is not already there. A row the user can
// see keeps the panel's scroll position: scrolling an on-screen row to the center moved
// the list out from under the pointer after a badge click (GitHub issue 266). A row that
// is partly cut off stays put when the click came from inside the panel (the pointer is on
// it) and is centered otherwise; an off-screen row is centered.
void scroll_layer_row_into_view(QListWidget& list, QListWidgetItem* item, bool clicked_in_panel) {
  if (item == nullptr) {
    return;
  }
  const auto row_rect = list.visualItemRect(item);
  const auto viewport_rect = list.viewport()->rect();
  if (viewport_rect.contains(row_rect)) {
    return;
  }
  if (clicked_in_panel && row_rect.intersects(viewport_rect)) {
    return;
  }
  list.scrollToItem(item, QAbstractItemView::PositionAtCenter);
}

bool layer_name_matches_filter(const Layer& layer, const QString& text) {
  return text.isEmpty() || QString::fromStdString(layer.name()).contains(text, Qt::CaseInsensitive);
}

// The filter menu's Layer Type of a layer: exactly one, the one its row shows
// (layer_content_thumbnail_tooltip's order). Text, Smart Object and shape layers are
// pixel-kind layers that carry metadata, so LayerKind alone files them all under Pixel.
std::uint32_t layer_list_filter_kind(const Layer& layer) {
  if (layer.kind() == LayerKind::Group) {
    return kLayerFilterFolder;
  }
  if (layer.kind() == LayerKind::Adjustment) {
    return kLayerFilterAdjustment;
  }
  if (layer.kind() == LayerKind::Text || layer_is_text(layer)) {
    return kLayerFilterText;
  }
  if (layer.kind() == LayerKind::SmartObject || layer_is_smart_object(layer)) {
    return kLayerFilterSmartObject;
  }
  if (layer_is_fill_layer(layer)) {
    return kLayerFilterAdjustment;
  }
  if (layer.kind() == LayerKind::Vector || layer_is_vector_shape(layer)) {
    return kLayerFilterShape;
  }
  return kLayerFilterPixel;
}

// The filter menu's Blend Mode: the layer blends in a mode other than the one its kind
// starts with. A layer and an artboard start at Normal and a folder at Pass Through, so a
// folder set to Normal counts and Pass Through never does.
bool layer_has_chosen_blend_mode(const Layer& layer) {
  const auto mode = layer.blend_mode();
  if (mode == BlendMode::PassThrough) {
    return false;
  }
  if (mode != BlendMode::Normal) {
    return true;
  }
  return layer.kind() == LayerKind::Group && !layer.artboard().has_value();
}

// The filter menu's Clipped (GitHub issue 866): the layer shows as clipped to the layer below,
// as its row's clip arrow does. A flag with nothing below it to clip to renders unclipped and
// is not listed; the base layer is not listed either. Only flagged layers walk the tree.
bool layer_row_is_clipped(const Layer& layer, const std::vector<Layer>& layers) {
  if (!layer.clipped() || layer.kind() == LayerKind::Group) {
    return false;
  }
  const auto location = find_layer_location(layers, layer.id());
  return location.has_value() && location->siblings != nullptr &&
         effective_clip_base(*location->siblings, location->index) != nullptr;
}

// The filter menu's criteria (GitHub issue 671): within a group any ticked item matches, and
// every group with a tick must match. `active_id` is listed by Selected only whatever the
// snapshot holds; the Background (`background`, null when the document has none) counts as
// locked, as its row shows. `layers` is the document's whole tree (Linked needs a partner).
bool layer_matches_list_filter(const Layer& layer, const LayerListFilter& filter, std::optional<LayerId> active_id,
                               const Layer* background, const std::vector<Layer>& layers) {
  if (filter.kinds != 0U && (filter.kinds & layer_list_filter_kind(layer)) == 0U) {
    return false;
  }
  if (filter.properties != 0U) {
    const auto has = [&filter](std::uint32_t bit) { return (filter.properties & bit) != 0U; };
    const bool matches =
        (has(kLayerFilterHasMask) && (layer.mask().has_value() || layer.vector_mask() != nullptr)) ||
        (has(kLayerFilterHasStyle) && layer.layer_style().effect_count() > 0) ||
        (has(kLayerFilterHasBlendMode) && layer_has_chosen_blend_mode(layer)) ||
        (has(kLayerFilterHidden) && !layer.visible()) ||
        (has(kLayerFilterLocked) && ((layer_lock_flags(layer) & kLayerLockAll) != kLayerLockNone ||
                                     (background != nullptr && background->id() == layer.id()))) ||
        // Linked as the row's chain badge: a group left with one member is not linked. Only
        // layers with a link group walk the tree.
        (has(kLayerFilterLinked) && layer.link_group() != 0U &&
         effective_link_group(layers, layer.id()) != 0U) ||
        (has(kLayerFilterHasSmartFilters) && layer.smart_filter_stack() != nullptr) ||
        (has(kLayerFilterClipped) && layer_row_is_clipped(layer, layers));
    if (!matches) {
      return false;
    }
  }
  if (filter.colors != 0U) {
    // An index Patchy does not know shows as no color.
    const auto label = layer.color_label() <= kLayerColorLast ? layer.color_label() : kLayerColorNone;
    if ((filter.colors & (1U << label)) == 0U) {
      return false;
    }
  }
  if (filter.selected_only && !filter.selected_ids.contains(layer.id()) &&
      !(active_id.has_value() && *active_id == layer.id())) {
    return false;
  }
  return true;
}

// Lets a click tick several filter criteria in a row: a checkable entry toggles and the menu
// stays open. Keyboard activation and every other entry close it as usual.
class LayerFilterMenuKeepOpen final : public QObject {
public:
  using QObject::QObject;

protected:
  bool eventFilter(QObject* watched, QEvent* event) override {
    if (event->type() == QEvent::MouseButtonRelease) {
      auto* menu = qobject_cast<QMenu*>(watched);
      const auto* mouse = static_cast<QMouseEvent*>(event);
      if (menu != nullptr && mouse->button() == Qt::LeftButton) {
        auto* action = menu->actionAt(mouse->position().toPoint());
        if (action != nullptr && action->isCheckable() && action->isEnabled() && action->menu() == nullptr) {
          action->trigger();
          return true;
        }
      }
    }
    return QObject::eventFilter(watched, event);
  }
};

}  // namespace

bool MainWindow::layer_list_filter_active() const {
  return (layer_name_filter_edit_ != nullptr && !layer_name_filter_edit_->text().isEmpty()) ||
         (has_active_document() && session().layer_filter.active());
}

void MainWindow::set_layer_list_filter_bit(int group, std::uint32_t bit, bool on) {
  if (!has_active_document()) {
    return;
  }
  auto& filter = session().layer_filter;
  auto& field = group == 0 ? filter.kinds : group == 1 ? filter.properties : filter.colors;
  const auto updated = on ? (field | bit) : (field & ~bit);
  if (updated == field) {
    refresh_layer_filter_controls();
    return;
  }
  field = updated;
  refresh_layer_list_for_filter();
}

void MainWindow::set_layer_list_filter_selected_only(bool on) {
  if (!has_active_document()) {
    return;
  }
  auto& filter = session().layer_filter;
  if (filter.selected_only == on) {
    refresh_layer_filter_controls();
    return;
  }
  filter.selected_only = on;
  filter.selected_ids.clear();
  if (on) {
    for (const auto id : selected_layer_ids()) {
      filter.selected_ids.insert(id);
    }
    if (const auto active = std::as_const(document()).active_layer_id(); active.has_value()) {
      filter.selected_ids.insert(*active);
    }
  }
  refresh_layer_list_for_filter();
}

void MainWindow::clear_layer_list_filter_silently() {
  if (has_active_document()) {
    session().layer_filter = LayerListFilter{};
  }
  if (layer_name_filter_edit_ != nullptr && !layer_name_filter_edit_->text().isEmpty()) {
    // The caller rebuilds; blocking the signal avoids a second rebuild from textChanged.
    const QSignalBlocker blocker(layer_name_filter_edit_);
    layer_name_filter_edit_->clear();
  }
}

void MainWindow::clear_layer_list_filter() {
  if (!layer_list_filter_active()) {
    refresh_layer_filter_controls();
    return;
  }
  clear_layer_list_filter_silently();
  refresh_layer_list_for_filter();
}

void MainWindow::refresh_layer_list_for_filter() {
  if (layer_list_ == nullptr || !has_active_document()) {
    refresh_layer_list();
    return;
  }
  const auto selected = selected_layer_ids();
  refresh_layer_list();
  // The rebuild selects the active row alone; give back the rest of a multi-selection that is
  // still listed. Nothing is restored while the active layer has no row: selecting other rows
  // would move the active layer.
  const auto active = std::as_const(document()).active_layer_id();
  if (selected.size() < 2U || !active.has_value() || layer_row_item(*layer_list_, *active) == nullptr) {
    return;
  }
  std::vector<LayerId> kept;
  for (const auto id : selected) {
    if (layer_row_item(*layer_list_, id) != nullptr) {
      kept.push_back(id);
    }
  }
  if (kept.size() > 1U) {
    select_layers_in_layer_list(kept, *active, true);
  }
}

void MainWindow::refresh_layer_filter_controls() {
  const LayerListFilter none;
  const auto& filter = has_active_document() ? session().layer_filter : none;
  const bool active = filter.active();
  if (layer_filter_button_ != nullptr && layer_filter_button_->property("layerFilterActive").toBool() != active) {
    layer_filter_button_->setProperty("layerFilterActive", active);
    layer_filter_button_->style()->unpolish(layer_filter_button_);
    layer_filter_button_->style()->polish(layer_filter_button_);
    layer_filter_button_->update();
  }
  if (layer_filter_clear_button_ != nullptr && !layer_filter_clear_button_->isHidden() != active) {
    layer_filter_clear_button_->setVisible(active);
  }
  if (layer_filter_menu_ == nullptr) {
    return;
  }
  const auto sync = [&filter](QMenu* menu) {
    for (auto* action : menu->actions()) {
      const auto group = action->property("layerFilterGroup");
      if (!group.isValid()) {
        continue;
      }
      const auto bit = action->property("layerFilterBit").toUInt();
      bool checked = false;
      switch (group.toInt()) {
        case 0: checked = (filter.kinds & bit) != 0U; break;
        case 1: checked = (filter.properties & bit) != 0U; break;
        case 2: checked = (filter.colors & bit) != 0U; break;
        default: checked = filter.selected_only; break;
      }
      const QSignalBlocker blocker(action);
      action->setChecked(checked);
    }
  };
  sync(layer_filter_menu_);
  if (auto* colors = layer_filter_menu_->findChild<QMenu*>(QStringLiteral("layerFilterColorMenu")); colors != nullptr) {
    sync(colors);
    // The submenu's own entry says how many colors it filters by.
    const auto count = std::popcount(filter.colors);
    colors->menuAction()->setText(count > 0 ? tr("Row Color (%1)").arg(count) : tr("Row Color"));
  }
}

void MainWindow::build_layer_filter_menu() {
  if (layer_filter_menu_ != nullptr) {
    return;
  }
  layer_filter_menu_ = new QMenu(this);
  layer_filter_menu_->setObjectName(QStringLiteral("layerFilterMenu"));
  auto* keep_open = new LayerFilterMenuKeepOpen(layer_filter_menu_);
  layer_filter_menu_->installEventFilter(keep_open);
  const auto add_header = [](QMenu* menu, const char* text, const char* object_name) {
    auto* action = menu->addAction(MainWindow::tr(text));
    action->setObjectName(QLatin1String(object_name));
    action->setEnabled(false);
    action->setMenuRole(QAction::NoRole);
    bind_action_text(action, text);
  };
  const auto add_toggle = [this](QMenu* menu, const char* text, const char* object_name, int group,
                                 std::uint32_t bit) {
    auto* action = menu->addAction(tr(text));
    action->setObjectName(QLatin1String(object_name));
    action->setCheckable(true);
    action->setMenuRole(QAction::NoRole);
    action->setProperty("layerFilterGroup", group);
    action->setProperty("layerFilterBit", static_cast<uint>(bit));
    bind_action_text(action, text);
    connect(action, &QAction::triggered, this, [this, group, bit](bool checked) {
      if (group == 3) {
        set_layer_list_filter_selected_only(checked);
      } else {
        set_layer_list_filter_bit(group, bit, checked);
      }
    });
    return action;
  };
  auto* menu = layer_filter_menu_;
  add_header(menu, QT_TR_NOOP("Layer Type"), "layerFilterTypeHeader");
  add_toggle(menu, QT_TR_NOOP("Pixel"), "layerFilterPixelAction", 0, kLayerFilterPixel);
  add_toggle(menu, QT_TR_NOOP("Text"), "layerFilterTextAction", 0, kLayerFilterText);
  add_toggle(menu, QT_TR_NOOP("Shape"), "layerFilterShapeAction", 0, kLayerFilterShape);
  add_toggle(menu, QT_TR_NOOP("Fill or Adjustment"), "layerFilterAdjustmentAction", 0, kLayerFilterAdjustment);
  add_toggle(menu, QT_TR_NOOP("Smart Object"), "layerFilterSmartObjectAction", 0, kLayerFilterSmartObject);
  add_toggle(menu, QT_TR_NOOP("Folder"), "layerFilterFolderAction", 0, kLayerFilterFolder);
  menu->addSeparator();
  add_header(menu, QT_TR_NOOP("Properties"), "layerFilterPropertiesHeader");
  // Order and wording: GitHub issue 866. What a layer carries, then its state; the header
  // already says these are properties, so the entries need no "Has".
  add_toggle(menu, QT_TR_NOOP("Mask"), "layerFilterMaskAction", 1, kLayerFilterHasMask);
  add_toggle(menu, QT_TR_NOOP("Clipped"), "layerFilterClippedAction", 1, kLayerFilterClipped);
  add_toggle(menu, QT_TR_NOOP("Layer Styles"), "layerFilterStyleAction", 1, kLayerFilterHasStyle);
  add_toggle(menu, QT_TR_NOOP("Blend Mode"), "layerFilterBlendModeAction", 1, kLayerFilterHasBlendMode);
  add_toggle(menu, QT_TR_NOOP("Smart Filters"), "layerFilterSmartFiltersAction", 1, kLayerFilterHasSmartFilters);
  add_toggle(menu, QT_TR_NOOP("Hidden"), "layerFilterHiddenAction", 1, kLayerFilterHidden);
  add_toggle(menu, QT_TR_NOOP("Locked"), "layerFilterLockedAction", 1, kLayerFilterLocked);
  add_toggle(menu, QT_TR_NOOP("Linked"), "layerFilterLinkedAction", 1, kLayerFilterLinked);
  menu->addSeparator();
  auto* colors = menu->addMenu(tr("Row Color"));
  colors->setObjectName(QStringLiteral("layerFilterColorMenu"));
  colors->menuAction()->setObjectName(QStringLiteral("layerFilterColorMenuAction"));
  colors->menuAction()->setMenuRole(QAction::NoRole);
  colors->installEventFilter(keep_open);
  struct ColorEntry {
    LayerColorLabel label;
    const char* text;
    const char* object_name;
    QColor ThemePalette::* role;
  };
  // The Layer > Color names and swatches, in the same hue order (kLayerColorMenuOrder).
  const std::array<ColorEntry, kLayerColorLast> entries{{
      {kLayerColorRed, QT_TR_NOOP("Red"), "layerFilterColorRedAction", &ThemePalette::layer_color_red},
      {kLayerColorOrange, QT_TR_NOOP("Orange"), "layerFilterColorOrangeAction", &ThemePalette::layer_color_orange},
      {kLayerColorYellow, QT_TR_NOOP("Yellow"), "layerFilterColorYellowAction", &ThemePalette::layer_color_yellow},
      {kLayerColorGreen, QT_TR_NOOP("Green"), "layerFilterColorGreenAction", &ThemePalette::layer_color_green},
      {kLayerColorSeafoam, QT_TR_NOOP("Seafoam"), "layerFilterColorSeafoamAction", &ThemePalette::layer_color_seafoam},
      {kLayerColorBlue, QT_TR_NOOP("Blue"), "layerFilterColorBlueAction", &ThemePalette::layer_color_blue},
      {kLayerColorIndigo, QT_TR_NOOP("Indigo"), "layerFilterColorIndigoAction", &ThemePalette::layer_color_indigo},
      {kLayerColorMagenta, QT_TR_NOOP("Magenta"), "layerFilterColorMagentaAction", &ThemePalette::layer_color_magenta},
      {kLayerColorFuchsia, QT_TR_NOOP("Fuchsia"), "layerFilterColorFuchsiaAction", &ThemePalette::layer_color_fuchsia},
      {kLayerColorViolet, QT_TR_NOOP("Violet"), "layerFilterColorVioletAction", &ThemePalette::layer_color_violet},
      {kLayerColorGray, QT_TR_NOOP("Gray"), "layerFilterColorGrayAction", &ThemePalette::layer_color_gray},
  }};
  for (const auto& entry : entries) {
    auto* action = add_toggle(colors, entry.text, entry.object_name, 2, 1U << entry.label);
    // The same swatch glyph as Layer > Color (populate_layer_color_actions).
    action->setIcon(themed_glyph_icon(QStringLiteral("layer-color-%1").arg(entry.label), 16.0, entry.role,
                                      [](QPainter& painter, const QColor& ink) {
                                        painter.setPen(Qt::NoPen);
                                        painter.setBrush(ink);
                                        painter.drawRoundedRect(QRectF(2.0, 2.0, 12.0, 12.0), 2.5, 2.5);
                                      }));
  }
  menu->addSeparator();
  add_toggle(menu, QT_TR_NOOP("Selected Only"), "layerFilterSelectedOnlyAction", 3, 0U);
  menu->addSeparator();
  auto* clear = menu->addAction(tr("Clear Filter"));
  clear->setObjectName(QStringLiteral("layerFilterClearAction"));
  clear->setMenuRole(QAction::NoRole);
  bind_action_text(clear, QT_TR_NOOP("Clear Filter"));
  connect(clear, &QAction::triggered, this, [this] { clear_layer_list_filter(); });
  connect(menu, &QMenu::aboutToShow, this, [this] { refresh_layer_filter_controls(); });
  refresh_layer_filter_controls();
}

void MainWindow::show_layer_filter_menu() {
  if (layer_filter_menu_ == nullptr || layer_filter_button_ == nullptr || !has_active_document()) {
    return;
  }
  layer_filter_menu_->popup(layer_filter_button_->mapToGlobal(QPoint(0, layer_filter_button_->height())));
}

void MainWindow::reveal_layer_in_layer_list(LayerId id, bool clicked_in_panel) {
  if (layer_list_ == nullptr) {
    return;
  }

  std::vector<LayerId> ancestors;
  if (!collect_layer_ancestor_groups(document().layers(), id, ancestors)) {
    return;
  }
  // The row set only changes when a collapsed ancestor has to open or the
  // name filter has to go; otherwise the row already exists and a full
  // rebuild (every row widget reconstructed, ~5 s on a 2000-layer document)
  // would only reproduce it. Rebuild on structural change alone.
  bool rows_change = false;
  for (const auto ancestor_id : ancestors) {
    rows_change = session().collapsed_layer_groups.erase(ancestor_id) > 0 || rows_change;
  }

  if (layer_list_filter_active()) {
    auto& filter = session().layer_filter;
    // Selected only follows a selection made outside the panel (issue 671).
    if (filter.selected_only && !clicked_in_panel && filter.selected_ids != std::set<LayerId>{id}) {
      filter.selected_ids = {id};
      rows_change = true;
    }
    const auto* target = std::as_const(document()).find_layer(id);
    const auto* background = document_background_layer();
    const auto name_text = layer_name_filter_edit_ != nullptr ? layer_name_filter_edit_->text() : QString();
    if (target == nullptr || !layer_name_matches_filter(*target, name_text) ||
        !layer_matches_list_filter(*target, filter, id, background, std::as_const(document()).layers())) {
      // The whole filter goes, name text and criteria (the refresh below re-reads them).
      clear_layer_list_filter_silently();
      rows_change = true;
    }
  }

  auto* item = layer_row_item(*layer_list_, id);
  if (rows_change || item == nullptr) {
    layer_filter_pending_active_ = id;
    refresh_layer_list();
    layer_filter_pending_active_.reset();
    item = layer_row_item(*layer_list_, id);
  }
  if (item == nullptr) {
    return;
  }
  layer_list_->setCurrentItem(item, QItemSelectionModel::ClearAndSelect);
  // The selection handler can pump events (its processing overlay), and a queued
  // list rebuild run there deletes every row item: look the row up again.
  item = layer_row_item(*layer_list_, id);
  if (item != nullptr) {
    scroll_layer_row_into_view(*layer_list_, item, clicked_in_panel);
  }
  restyle_layer_rows(layer_list_);
  // The rebuild may have silently selected this row already, in which case
  // setCurrentItem emits no selection change to refresh the status count.
  report_layer_selection_count(selected_layer_ids());
}

void MainWindow::deselect_all_layers() {
  if (!has_active_document() || layer_list_ == nullptr) {
    return;
  }
  if (preview_dialog_edit_locked()) {
    show_preview_dialog_edit_lock_message();
    return;
  }
  finish_active_text_editor();
  {
    // QItemSelectionModel::clear() emits selectionChanged before it drops the
    // current index, so an unblocked set_active_layer_from_selection would
    // re-assert the old active layer from the still-current row.
    const QSignalBlocker blocker(layer_list_);
    if (auto* selection_model = layer_list_->selectionModel(); selection_model != nullptr) {
      selection_model->clear();
    }
  }
  document().clear_active_layer();
  if (canvas_ != nullptr) {
    canvas_->set_layer_edit_target(CanvasWidget::LayerEditTarget::Content);
    canvas_->set_selected_layer_ids({});
    canvas_->set_panel_selected_layer_ids({});
    update_layer_target_styles(layer_list_, std::nullopt, canvas_->layer_edit_target());
  }
  report_layer_selection_count({});
  refresh_combine_shapes_action_states();
  refresh_layer_alignment_action_states();
  restyle_layer_rows(layer_list_);
  refresh_layer_controls();
  refresh_options_bar();
  refresh_paths_panel();
}

// Photoshop's Select > All Layers (GitHub issue 479): every row the panel shows, collapsed
// groups as their group row and the Background left out. The active layer stays when it is
// one of them, else the topmost row takes it.
void MainWindow::select_all_layers() {
  if (!has_active_document() || layer_list_ == nullptr) {
    return;
  }
  if (preview_dialog_edit_locked()) {
    show_preview_dialog_edit_lock_message();
    return;
  }
  finish_active_text_editor();
  const auto* background = document_background_layer();
  std::vector<LayerId> ids;
  for (int row = 0; row < layer_list_->count(); ++row) {
    const auto* item = layer_list_->item(row);
    if (item == nullptr) {
      continue;
    }
    const auto id = static_cast<LayerId>(item->data(kLayerIdRole).toULongLong());
    if (background == nullptr || background->id() != id) {
      ids.push_back(id);
    }
  }
  if (ids.empty()) {
    statusBar()->showMessage(tr("No layers to select"));
    return;
  }
  const auto active = std::as_const(document()).active_layer_id();
  const auto active_id =
      active.has_value() && std::find(ids.begin(), ids.end(), *active) != ids.end() ? *active : ids.front();
  if (canvas_ != nullptr) {
    // A pick even when it selects what already was (one layer): GitHub issue 785.
    canvas_->show_move_transform_box_for_layer_pick();
  }
  select_layers_in_layer_list(ids, active_id);
  refresh_options_bar();
}

// Select > Layer Below / Layer Above (GitHub issue 541): Photoshop's Alt+[ and Alt+] walk the
// panel's rows (a collapsed group is its one row) and wrap around at the ends (philipzae's
// follow-up). Without an active layer, Layer Below takes the top row and Layer Above the bottom
// one. Extend (Alt+Shift) adds the row past the selection's lowest or highest row and makes it
// active; it stops at the ends, since wrapping would add the far end of the stack.
void MainWindow::step_layer_selection(int direction, bool extend) {
  if (!has_active_document() || layer_list_ == nullptr || direction == 0) {
    return;
  }
  if (preview_dialog_edit_locked()) {
    show_preview_dialog_edit_lock_message();
    return;
  }
  finish_active_text_editor();
  std::vector<LayerId> rows;
  for (int row = 0; row < layer_list_->count(); ++row) {
    if (const auto* item = layer_list_->item(row); item != nullptr) {
      rows.push_back(static_cast<LayerId>(item->data(kLayerIdRole).toULongLong()));
    }
  }
  if (rows.empty()) {
    return;
  }
  // Rows run top of the stack first, so a step down the stack is a step down the list.
  const int step = direction < 0 ? 1 : -1;
  const auto row_of = [&rows](LayerId id) {
    const auto found = std::find(rows.begin(), rows.end(), id);
    return found == rows.end() ? -1 : static_cast<int>(found - rows.begin());
  };
  const auto active = std::as_const(document()).active_layer_id();
  const int active_row = active.has_value() ? row_of(*active) : -1;
  auto selected = selected_layer_ids();
  int from = active_row;
  if (extend) {
    for (const auto id : selected) {
      const int row = row_of(id);
      if (row >= 0 && (from < 0 || (step > 0 ? row > from : row < from))) {
        from = row;
      }
    }
  }
  const int count = static_cast<int>(rows.size());
  int target = from < 0 ? (step > 0 ? 0 : count - 1) : from + step;
  if (target < 0 || target >= count) {
    if (extend) {
      return;
    }
    target = (target + count) % count;
  }
  const auto target_id = rows[static_cast<std::size_t>(target)];
  if (canvas_ != nullptr) {
    canvas_->show_move_transform_box_for_layer_pick();  // a pick, as above (GitHub issue 785)
  }
  if (!extend || from < 0) {
    select_layers_in_layer_list({target_id}, target_id);
  } else {
    if (std::find(selected.begin(), selected.end(), target_id) == selected.end()) {
      selected.push_back(target_id);
    }
    select_layers_in_layer_list(selected, target_id);
  }
  refresh_options_bar();
}

void MainWindow::select_only_layer_if_none_active() {
  if (!has_active_document() || layer_list_ == nullptr || preview_dialog_edit_locked()) {
    return;
  }
  const auto& doc = std::as_const(document());
  if (doc.active_layer_id().has_value()) {
    return;
  }
  if (const auto id = only_layer_id(doc.layers()); id.has_value()) {
    select_layers_in_layer_list({*id}, *id);
    refresh_options_bar();
  }
}

bool MainWindow::require_target_layer(const QString& command) {
  select_only_layer_if_none_active();
  if (!has_active_document() || !selected_or_active_layer_ids().empty()) {
    return true;  // no document: the caller's own guard decides
  }
  show_select_layer_first(command);
  return false;
}

void MainWindow::show_select_layer_first(const QString& command) {
  show_status_error(select_layer_first_message(command));
}

void MainWindow::select_layers_in_layer_list(const std::vector<LayerId>& ids, LayerId active_id,
                                             bool clicked_in_panel) {
  if (layer_list_ == nullptr) {
    return;
  }
  if (ids.empty()) {
    deselect_all_layers();
    return;
  }

  std::vector<LayerId> present_ids;
  present_ids.reserve(ids.size());
  auto filter_matches_all = true;
  // Same rule as reveal_layer_in_layer_list: rebuild the rows only when a
  // collapsed ancestor opens, the filter clears, or a target has no row yet.
  bool rows_change = false;
  const auto filter_text = layer_name_filter_edit_ != nullptr ? layer_name_filter_edit_->text() : QString();
  for (const auto id : ids) {
    const auto* layer = document().find_layer(id);
    if (layer == nullptr) {
      continue;
    }
    present_ids.push_back(id);
    std::vector<LayerId> ancestors;
    if (collect_layer_ancestor_groups(document().layers(), id, ancestors)) {
      for (const auto ancestor_id : ancestors) {
        rows_change = session().collapsed_layer_groups.erase(ancestor_id) > 0 || rows_change;
      }
    }
    if (!layer_name_matches_filter(*layer, filter_text)) {
      filter_matches_all = false;
    }
    if (layer_row_item(*layer_list_, id) == nullptr) {
      rows_change = true;
    }
  }
  if (present_ids.empty()) {
    return;
  }
  if (auto& criteria = session().layer_filter; criteria.active()) {
    // Selected only follows a selection made outside the panel (issue 671).
    if (criteria.selected_only && !clicked_in_panel) {
      std::set<LayerId> now(present_ids.begin(), present_ids.end());
      if (criteria.selected_ids != now) {
        criteria.selected_ids = std::move(now);
        rows_change = true;
      }
    }
    const auto* background = document_background_layer();
    for (const auto id : present_ids) {
      const auto* layer = std::as_const(document()).find_layer(id);
      if (layer == nullptr ||
          !layer_matches_list_filter(*layer, criteria, active_id, background, std::as_const(document()).layers())) {
        filter_matches_all = false;
      }
    }
  }
  if (!filter_matches_all) {
    // The whole filter goes, name text and criteria (the refresh below re-reads them).
    clear_layer_list_filter_silently();
    rows_change = true;
  }

  if (rows_change) {
    layer_filter_pending_active_ = active_id;
    refresh_layer_list();
    layer_filter_pending_active_.reset();
  }
  auto* selection_model = layer_list_->selectionModel();
  auto* model = layer_list_->model();
  if (selection_model == nullptr || model == nullptr) {
    return;
  }
  QItemSelection selection;
  QListWidgetItem* active_item = nullptr;
  for (int row = 0; row < layer_list_->count(); ++row) {
    auto* item = layer_list_->item(row);
    if (item == nullptr) {
      continue;
    }
    const auto row_id = static_cast<LayerId>(item->data(kLayerIdRole).toULongLong());
    if (std::find(present_ids.begin(), present_ids.end(), row_id) == present_ids.end()) {
      continue;
    }
    selection.select(model->index(row, 0), model->index(row, 0));
    if (row_id == active_id) {
      active_item = item;
    }
  }
  if (selection.isEmpty()) {
    return;
  }
  // Move the current index silently first so the single select() below emits
  // one itemSelectionChanged, which pushes the whole set back to the canvas
  // (same ordering as LayerListWidget::select_range_to_item).
  if (active_item != nullptr) {
    selection_model->setCurrentIndex(layer_list_->indexFromItem(active_item), QItemSelectionModel::NoUpdate);
  }
  const auto selection_unchanged = selection_model->selection() == selection;
  selection_model->select(selection, QItemSelectionModel::ClearAndSelect);
  if (selection_unchanged) {
    // refresh_layer_list silently selects the active row. Collapsing onto it
    // still needs the shared handler, including its selection-count message.
    set_active_layer_from_selection();
  }
  scroll_layer_row_into_view(*layer_list_, active_item, clicked_in_panel);
  restyle_layer_rows(layer_list_);
}

void MainWindow::set_layer_visibility_from_item(QListWidgetItem* item) {
  if (updating_layer_list_ || item == nullptr) {
    return;
  }
  set_layer_visibility(static_cast<LayerId>(item->data(kLayerIdRole).toULongLong()),
                       item->checkState() == Qt::Checked);
}

const Layer* MainWindow::nearest_hidden_ancestor_folder(LayerId id) const {
  if (!has_active_document()) {
    return nullptr;
  }
  const auto& doc = document();
  // Innermost folder first.
  std::vector<LayerId> ancestors;
  if (!collect_layer_ancestor_groups(doc.layers(), id, ancestors)) {
    return nullptr;
  }
  for (const auto ancestor_id : ancestors) {
    if (const auto* ancestor = doc.find_layer(ancestor_id); ancestor != nullptr && !ancestor->visible()) {
      return ancestor;
    }
  }
  return nullptr;
}

void MainWindow::set_layer_visibility(LayerId id, bool visible, std::uint64_t gesture) {
  if (!has_active_document()) {
    return;
  }
  auto* layer = document().find_layer(id);
  if (layer == nullptr || layer->visible() == visible) {
    return;
  }
  // The hidden folder holding the layer, read before anything changes.
  const auto* hidden_ancestor = nearest_hidden_ancestor_folder(id);
  const bool in_hidden_folder = hidden_ancestor != nullptr;
  const auto hidden_folder_name = in_hidden_folder ? QString::fromStdString(hidden_ancestor->name()) : QString();
  const bool hidden_folder_is_artboard = in_hidden_folder && layer_is_artboard(*hidden_ancestor);

  layer->set_visible(visible);
  // Not undoable (docs/layer-panel-row-controls.md), but it changes what a save writes, so
  // closing afterwards must offer to save like any other edit.
  mark_session_modified(session());
  const auto is_group = layer->kind() == LayerKind::Group;
  QListWidgetItem* item = nullptr;
  if (layer_list_ != nullptr) {
    for (int row = 0; row < layer_list_->count(); ++row) {
      auto* candidate = layer_list_->item(row);
      if (candidate != nullptr && static_cast<LayerId>(candidate->data(kLayerIdRole).toULongLong()) == id) {
        item = candidate;
        break;
      }
    }
  }
  if (item != nullptr) {
    // setCheckState emits itemChanged; the guard keeps it from re-entering via
    // set_layer_visibility_from_item.
    const auto was_updating = updating_layer_list_;
    updating_layer_list_ = true;
    item->setCheckState(visible ? Qt::Checked : Qt::Unchecked);
    if (auto* row_widget = layer_list_->itemWidget(item); row_widget != nullptr) {
      if (auto* visibility = row_widget->findChild<QToolButton*>(QStringLiteral("layerVisibilityCheck"));
          visibility != nullptr) {
        QSignalBlocker visibility_blocker(visibility);
        visibility->setChecked(visible);
        update_layer_visibility_button(visibility, visible);
      }
      // Inside a hidden folder the row's text and badges stay dimmed whatever the eye says.
      const bool shown = visible && !in_hidden_folder;
      if (auto* name = row_widget->findChild<QLabel*>(QStringLiteral("layerRowName")); name != nullptr) {
        name->setEnabled(shown);
      }
      if (auto* details = row_widget->findChild<QLabel*>(QStringLiteral("layerRowDetails")); details != nullptr) {
        details->setEnabled(shown);
      }
      set_layer_row_badges_dimmed(row_widget, !shown);
    }
    updating_layer_list_ = was_updating;
  }
  canvas_->layer_visibility_changed(id);
  refresh_layer_controls();
  if (is_group) {
    refresh_layer_list();
  } else {
    restyle_layer_rows(layer_list_);
  }
  if (visible && in_hidden_folder) {
    // The eye went on and the canvas did not change: say why, once (local-085).
    statusBar()->showMessage(
        hidden_folder_is_artboard
            ? tr("Artboard \"%1\" is hidden. Show it to see this layer.").arg(hidden_folder_name)
            : tr("Folder \"%1\" is hidden. Show it to see this layer.").arg(hidden_folder_name));
    hidden_folder_hint_gesture_ = gesture;
    return;
  }
  if (gesture != 0 && gesture == hidden_folder_hint_gesture_) {
    // Later eyes of the same press-drag leave the hidden-folder message readable.
    return;
  }
  hidden_folder_hint_gesture_ = 0;
  statusBar()->showMessage(visible ? tr("Layer shown") : tr("Layer hidden"));
}

namespace {

void collect_layer_visibility(const std::vector<Layer>& layers, std::vector<std::pair<LayerId, bool>>& out) {
  for (const auto& layer : layers) {
    out.emplace_back(layer.id(), layer.visible());
    collect_layer_visibility(layer.children(), out);
  }
}

}  // namespace

void MainWindow::isolate_layer_visibility(LayerId id) {
  if (!has_active_document()) {
    return;
  }
  std::vector<LayerId> ancestor_list;
  if (!collect_layer_ancestor_groups(std::as_const(document()).layers(), id, ancestor_list)) {
    return;
  }

  std::vector<std::pair<LayerId, bool>> capture;
  collect_layer_visibility(std::as_const(document()).layers(), capture);

  auto& isolation = session().visibility_isolation;
  const bool isolation_current = isolation.has_value() && capture == isolation->applied;
  if (isolation_current && isolation->isolated_id == id) {
    for (const auto& [saved_id, saved_visible] : isolation->saved) {
      if (auto* layer = document().find_layer(saved_id); layer != nullptr) {
        layer->set_visible(saved_visible);
      }
    }
    isolation.reset();
    canvas_->document_changed();
    refresh_layer_list();
    refresh_layer_controls();
    statusBar()->showMessage(tr("Restored layer visibility"));
    return;
  }

  if (!isolation_current) {
    // Alt-clicking another eye while isolated keeps the original snapshot, so
    // the eventual restore returns to the true pre-isolation state.
    isolation.emplace();
    isolation->saved = std::move(capture);
  }

  const std::set<LayerId> ancestors(ancestor_list.begin(), ancestor_list.end());

  // Mutations go through find_layer: mutable children() bumps revisions.
  const std::function<void(const std::vector<Layer>&)> apply = [&](const std::vector<Layer>& layers) {
    for (const auto& layer : layers) {
      if (layer.id() == id) {
        // Descendants keep their own flags so the isolated folder shows as-is.
        document().find_layer(layer.id())->set_visible(true);
        continue;
      }
      document().find_layer(layer.id())->set_visible(ancestors.count(layer.id()) != 0);
      apply(layer.children());
    }
  };
  apply(std::as_const(document()).layers());

  isolation->isolated_id = id;
  isolation->applied.clear();
  collect_layer_visibility(std::as_const(document()).layers(), isolation->applied);
  canvas_->document_changed();
  refresh_layer_list();
  refresh_layer_controls();
  statusBar()->showMessage(tr("Hid other layers"));
}

void MainWindow::set_all_layers_visible(bool visible) {
  if (!has_active_document()) {
    return;
  }
  if (preview_dialog_edit_locked()) {
    show_preview_dialog_edit_lock_message();
    return;
  }
  bool changed = false;
  // Mutations go through find_layer: mutable children() bumps revisions.
  const std::function<void(const std::vector<Layer>&)> apply = [&](const std::vector<Layer>& layers) {
    for (const auto& layer : layers) {
      if (layer.visible() != visible) {
        document().find_layer(layer.id())->set_visible(visible);
        changed = true;
      }
      apply(layer.children());
    }
  };
  apply(std::as_const(document()).layers());
  if (changed) {
    // Not undoable, like an eye click, but a save writes it.
    mark_session_modified(session());
    canvas_->document_changed();
    refresh_layer_list();
    refresh_layer_controls();
  }
  statusBar()->showMessage(visible ? tr("Showed all layers") : tr("Hid all layers"));
}

// Layer > Hide Layers / Show Layers (GitHub issue 546): hides the selected layers when any of
// them shows, else shows them all. Outside history, like the eye
// (docs/layer-panel-row-controls.md).
void MainWindow::toggle_selected_layers_visibility() {
  if (!has_active_document()) {
    return;
  }
  if (preview_dialog_edit_locked()) {
    show_preview_dialog_edit_lock_message();
    return;
  }
  const auto ids = selected_or_active_layer_ids();
  if (ids.empty()) {
    statusBar()->showMessage(tr("No layers selected"));
    return;
  }
  const auto& doc = std::as_const(document());
  const bool any_visible = std::any_of(ids.begin(), ids.end(), [&doc](LayerId id) {
    const auto* layer = doc.find_layer(id);
    return layer != nullptr && layer->visible();
  });
  const bool visible = !any_visible;
  bool changed = false;
  for (const auto id : ids) {
    auto* layer = document().find_layer(id);
    if (layer == nullptr || layer->visible() == visible) {
      continue;
    }
    layer->set_visible(visible);
    changed = true;
    canvas_->layer_visibility_changed(id);
  }
  if (changed) {
    // Not undoable, like an eye click, but a save writes it.
    mark_session_modified(session());
    // The rebuild keeps only the active row; a multi-selection stays selected so the next
    // press acts on the same layers.
    const auto active = doc.active_layer_id();
    refresh_layer_list();
    if (ids.size() > 1) {
      select_layers_in_layer_list(ids, active.value_or(ids.front()));
    }
    refresh_layer_controls();
  }
  refresh_layer_visibility_action_text();
  statusBar()->showMessage(visible ? tr("Layers shown") : tr("Layers hidden"));
}

void MainWindow::refresh_layer_visibility_action_text() {
  if (layer_toggle_visibility_action_ == nullptr) {
    return;
  }
  bool show = false;
  if (has_active_document()) {
    const auto ids = selected_or_active_layer_ids();
    const auto& doc = std::as_const(document());
    show = !ids.empty() && std::none_of(ids.begin(), ids.end(), [&doc](LayerId id) {
      const auto* layer = doc.find_layer(id);
      return layer != nullptr && layer->visible();
    });
  }
  layer_toggle_visibility_action_->setText(show ? tr("S&how Layers") : tr("&Hide Layers"));
}

// Cheap in-place sync of every row's check state and eye button with the document, for
// animation-preview playback: refresh_layer_list()'s full rebuild is far too heavy to run
// per frame. Group-child dimming and thumbnails are left alone; the full refresh that
// runs when playback stops settles everything.
void MainWindow::sync_layer_row_visibility_indicators() {
  if (!has_active_document() || layer_list_ == nullptr) {
    return;
  }
  const auto was_updating = updating_layer_list_;
  updating_layer_list_ = true;
  for (int row = 0; row < layer_list_->count(); ++row) {
    auto* item = layer_list_->item(row);
    if (item == nullptr) {
      continue;
    }
    const auto id = static_cast<LayerId>(item->data(kLayerIdRole).toULongLong());
    const auto* layer = std::as_const(document()).find_layer(id);
    if (layer == nullptr) {
      continue;
    }
    const bool visible = layer->visible();
    if ((item->checkState() == Qt::Checked) == visible) {
      continue;
    }
    item->setCheckState(visible ? Qt::Checked : Qt::Unchecked);
    if (auto* row_widget = layer_list_->itemWidget(item); row_widget != nullptr) {
      if (auto* visibility = row_widget->findChild<QToolButton*>(QStringLiteral("layerVisibilityCheck"));
          visibility != nullptr) {
        QSignalBlocker visibility_blocker(visibility);
        visibility->setChecked(visible);
        update_layer_visibility_button(visibility, visible);
      }
      if (auto* name = row_widget->findChild<QLabel*>(QStringLiteral("layerRowName")); name != nullptr) {
        name->setEnabled(visible);
      }
      if (auto* details = row_widget->findChild<QLabel*>(QStringLiteral("layerRowDetails")); details != nullptr) {
        details->setEnabled(visible);
      }
    }
  }
  updating_layer_list_ = was_updating;
  restyle_layer_rows(layer_list_);
}

void MainWindow::begin_deferred_panel_refreshes() {
  ++panel_refresh_deferral_depth_;
}

void MainWindow::end_deferred_panel_refreshes(bool retire_automation_rows,
                                              const std::vector<LayerId>* changed_rows) {
  if (panel_refresh_deferral_depth_ <= 0 || --panel_refresh_deferral_depth_ > 0) {
    return;
  }
  const bool layer_list = std::exchange(deferred_layer_list_refresh_, false);
  const bool retire = std::exchange(deferred_layer_list_retire_rows_, false) || retire_automation_rows;
  const bool layer_controls = std::exchange(deferred_layer_controls_refresh_, false);
  const bool options_bar = std::exchange(deferred_options_bar_refresh_, false);
  // The rows of `changed_rows` rebuilt where they stand. False as soon as one cannot be: the
  // rows replaced so far are right, and the full rebuild below covers the rest.
  const auto replace_changed_rows = [this, changed_rows] {
    if (changed_rows == nullptr || changed_rows->size() > kLayerRowsReplacedInPlaceLimit || !has_active_document()) {
      return false;
    }
    for (const auto id : *changed_rows) {
      // A layer inside a collapsed folder has no row to refresh.
      std::vector<LayerId> ancestors;
      if (collect_layer_ancestor_groups(std::as_const(document()).layers(), id, ancestors) &&
          std::ranges::any_of(ancestors, [this](LayerId ancestor) {
            return session().collapsed_layer_groups.contains(ancestor);
          })) {
        continue;
      }
      if (!replace_layer_row_in_place(id)) {
        return false;
      }
    }
    return true;
  };
  if (layer_list && !replace_changed_rows()) {
    refresh_layer_list(retire);
  }
  if (layer_controls) {
    refresh_layer_controls();
  }
  if (options_bar) {
    refresh_options_bar();
  }
}

void MainWindow::refresh_layer_list(bool retire_automation_rows, const std::function<void()>& progress) {
  if (layer_list_ == nullptr || updating_layer_list_) {
    return;
  }
  if (panel_refresh_deferral_depth_ > 0) {
    deferred_layer_list_refresh_ = true;
    deferred_layer_list_retire_rows_ = deferred_layer_list_retire_rows_ || retire_automation_rows;
    return;
  }
  ++layer_list_rebuild_count_;
  deferred_layer_rows_.clear();
  const auto started = std::chrono::steady_clock::now();
  const auto phase_ms = [](std::chrono::steady_clock::time_point from) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
  };
  const auto scroll_value = layer_list_->verticalScrollBar() != nullptr ? layer_list_->verticalScrollBar()->value() : 0;
  const auto horizontal_scroll_value =
      layer_list_->horizontalScrollBar() != nullptr ? layer_list_->horizontalScrollBar()->value() : 0;
  updating_layer_list_ = true;
  // A rebuild destroys the row holding an open inline rename editor; drop it
  // without committing rather than letting the destruction's focus-out commit
  // a half-typed name.
  if (auto* list = dynamic_cast<LayerListWidget*>(layer_list_); list != nullptr) {
    list->cancel_inline_rename();
  }
  QSignalBlocker blocker(layer_list_);
  layer_list_->setUpdatesEnabled(false);
  const auto clear_started = std::chrono::steady_clock::now();
  // QListWidget retires index widgets with deleteLater(). A long automation
  // evaluate() stays inside one outer event delivery, so ordinary nested pumps
  // can retain every previous generation until the script returns. Retire only
  // these detached rows on script-originated refreshes outside editable pauses;
  // never flush unrelated deferred deletions or change manual click lifetimes.
  std::vector<QPointer<QWidget>> retired_rows;
  if (retire_automation_rows && script_engine_host_ && script_engine_host_->run_active() &&
      unattended_automation() && !script_engine_host_->manual_edit_pause()) {
    retired_rows.reserve(static_cast<std::size_t>(layer_list_->count()));
    for (int row = 0; row < layer_list_->count(); ++row) {
      retired_rows.emplace_back(layer_list_->itemWidget(layer_list_->item(row)));
    }
  }
  layer_list_->clear();
  for (const auto& row : retired_rows) {
    if (row) { QCoreApplication::sendPostedEvents(row.data(), QEvent::DeferredDelete); }
  }
  const auto clear_ms = phase_ms(clear_started);
  auto* drag_source_list = dynamic_cast<LayerListWidget*>(layer_list_);
  if (!has_active_document()) {
    if (drag_source_list != nullptr) {
      drag_source_list->set_drag_source_session_id(0);
    }
    layer_list_->setUpdatesEnabled(true);
    updating_layer_list_ = false;
    refresh_layer_filter_controls();
    return;
  }

  const auto& doc = document();
  if (drag_source_list != nullptr) {
    // Cross-document drops resolve the dragged ids against this session.
    drag_source_list->set_drag_source_session_id(session().session_id);
  }
  auto& collapsed_groups = session().collapsed_layer_groups;
  std::set<LayerId> current_group_ids;
  collect_layer_group_ids(doc.layers(), current_group_ids);
  for (auto collapsed = collapsed_groups.begin(); collapsed != collapsed_groups.end();) {
    if (!current_group_ids.contains(*collapsed)) {
      collapsed = collapsed_groups.erase(collapsed);
    } else {
      ++collapsed;
    }
  }

  // Layer name filter: rows for non-matching layers are never created (the
  // same absent-row state collapsed folders use), so selection ranges, reorder
  // guards, and the thumbnail cache stay correct without a hidden-row state.
  // The set holds matches plus their ancestor groups; it is built in a
  // pre-pass because append_layers creates a group's row before recursing.
  // The filter menu's criteria (issue 671) combine with the name text the same way.
  const auto filter_text =
      layer_name_filter_edit_ != nullptr ? layer_name_filter_edit_->text() : QString();
  const auto& list_filter = session().layer_filter;
  const bool filter_active = !filter_text.isEmpty() || list_filter.active();
  const auto* background_layer = document_background_layer();
  // A selection change from outside the panel rebuilds before it selects its rows, so
  // Selected only lists the layer about to become active rather than the one leaving.
  const auto filter_active_id =
      layer_filter_pending_active_.has_value() ? layer_filter_pending_active_ : doc.active_layer_id();
  std::set<LayerId> filter_included_ids;
  if (filter_active) {
    std::function<bool(const Layer&)> mark_included = [&](const Layer& layer) {
      bool included = layer_name_matches_filter(layer, filter_text) &&
                      layer_matches_list_filter(layer, list_filter, filter_active_id, background_layer,
                                                doc.layers());
      for (const auto& child : layer.children()) {
        if (mark_included(child)) {
          included = true;  // No short-circuit: every subtree must be visited.
        }
      }
      if (included) {
        filter_included_ids.insert(layer.id());
      }
      return included;
    };
    for (const auto& layer : doc.layers()) {
      mark_included(layer);
    }
  }

  const auto active = doc.active_layer_id();
  const auto edit_target =
      canvas_ != nullptr ? canvas_->layer_edit_target() : CanvasWidget::LayerEditTarget::Content;
  int row_to_select = -1;
  double item_ms = 0.0;
  double widget_ms = 0.0;
  double set_widget_ms = 0.0;
  // The rebuild is three strictly-separated passes. Pass 1 creates and fully
  // configures every QListWidgetItem while it is still parentless (a setData
  // on an inserted item emits a model dataChanged the view answers with
  // layout work). Pass 2 inserts all items while NO row widgets exist yet,
  // because setItemWidget registers a persistent editor index and every
  // later model insert then pays an update walk over all of them - the
  // insert-with-widgets path made the rebuild quadratic in row count (~2.2 s
  // for the 622-row Affinity card template; batched, the item and insert
  // passes cost ~10 ms and the whole rebuild ~0.4 s, all of it genuine widget
  // construction and QSS polish). Pass 3 attaches the row widgets.
  const auto build_started = std::chrono::steady_clock::now();
  layer_list_arrow_column_ = layer_list_needs_arrow_column(doc);
  auto pending_rows = layer_list_row_specs(filter_active ? &filter_included_ids : nullptr);
  for (auto& pending : pending_rows) {
    pending.item = make_layer_list_item(pending, active);
  }
  item_ms += phase_ms(build_started);
  const auto insert_started = std::chrono::steady_clock::now();
  const auto session_layer = live_text_session_layer_id();
  for (const auto& pending : pending_rows) {
    layer_list_->addItem(pending.item);
    if (active.has_value() && *active == pending.layer->id()) {
      row_to_select = layer_list_->count() - 1;
    }
  }
  item_ms += phase_ms(insert_started);
  // A return to a document (GitHub issue 853): the rows' widgets are built once the view is
  // placed, those in view first (build_deferred_layer_rows below).
  const bool defer_rows = defer_offscreen_layer_rows_ && !progress && !pending_rows.empty();
  auto* attaching_list = defer_rows ? nullptr : dynamic_cast<LayerListWidget*>(layer_list_);
  if (attaching_list != nullptr) {
    attaching_list->set_attaching_rows(true);
  }
  for (const auto& pending : pending_rows) {
    if (defer_rows) {
      break;
    }
    const auto widget_started = std::chrono::steady_clock::now();
    auto* row_widget = make_layer_list_row_widget(pending, active, edit_target, session_layer);
    widget_ms += phase_ms(widget_started);
    const auto set_widget_started = std::chrono::steady_clock::now();
    layer_list_->setItemWidget(pending.item, row_widget);
    set_widget_ms += phase_ms(set_widget_started);
    if (progress) {
      progress();
    }
  }
  if (attaching_list != nullptr) {
    attaching_list->set_attaching_rows(false);
  }
  const auto build_ms = phase_ms(build_started);

  if (row_to_select >= 0) {
    layer_list_->setCurrentRow(row_to_select);
  } else if (auto* selection_model = layer_list_->selectionModel(); selection_model != nullptr) {
    selection_model->clear();
  }
  updating_layer_list_ = false;
  if (canvas_ != nullptr) {
    canvas_->set_selected_layer_ids(selected_layer_ids());
  }
  const auto restyle_started = std::chrono::steady_clock::now();
  restyle_layer_rows(layer_list_);
  const auto restyle_ms = phase_ms(restyle_started);
  const auto widths_started = std::chrono::steady_clock::now();
  if (auto* list = dynamic_cast<LayerListWidget*>(layer_list_); list != nullptr) {
    list->set_drag_blocked(filter_active);
    list->refresh_row_widths();
  }
  const auto widths_ms = phase_ms(widths_started);
  if (auto* scroll_bar = layer_list_->verticalScrollBar(); scroll_bar != nullptr) {
    scroll_bar->setValue(std::clamp(scroll_value, scroll_bar->minimum(), scroll_bar->maximum()));
  }
  if (auto* scroll_bar = layer_list_->horizontalScrollBar(); scroll_bar != nullptr) {
    scroll_bar->setValue(std::clamp(horizontal_scroll_value, scroll_bar->minimum(), scroll_bar->maximum()));
  }
  if (defer_rows) {
    const auto deferred_started = std::chrono::steady_clock::now();
    deferred_layer_rows_.reserve(pending_rows.size());
    for (const auto& pending : pending_rows) {
      deferred_layer_rows_.push_back({QPersistentModelIndex(layer_list_->indexFromItem(pending.item)),
                                      pending.layer->id(), pending.depth, pending.ancestors_visible,
                                      pending.group_expanded, pending.ancestor_lock_flags, pending.row_clipped,
                                      pending.background_row});
    }
    deferred_layer_rows_generation_ = layer_list_rebuild_count_;
    build_deferred_layer_rows(false);
    widget_ms += phase_ms(deferred_started);
  }
  const auto repaint_started = std::chrono::steady_clock::now();
  layer_list_->setUpdatesEnabled(true);
  layer_list_->viewport()->update();
  layer_list_->viewport()->repaint();
  const auto repaint_ms = phase_ms(repaint_started);
  // The Paths panel's transient layer-path row follows the active layer, and
  // every structural layer change funnels through here; the panel's
  // revision-keyed thumbnail cache keeps this cheap.
  const auto paths_started = std::chrono::steady_clock::now();
  refresh_paths_panel();
  const auto paths_ms = phase_ms(paths_started);
  std::ostringstream detail;
  detail << "rows=" << layer_list_->count() << " deferred=" << deferred_layer_rows_.size()
         << " clear_ms=" << clear_ms << " build_ms=" << build_ms
         << " item_ms=" << item_ms << " widget_ms=" << widget_ms
         << " set_widget_ms=" << set_widget_ms << " restyle_ms=" << restyle_ms
         << " widths_ms=" << widths_ms << " repaint_ms=" << repaint_ms << " paths_ms=" << paths_ms;
  log_ui_profile("refresh_layer_list", phase_ms(started), detail.str());
  refresh_layer_filter_controls();
}

std::vector<MainWindow::LayerListRowSpec> MainWindow::layer_list_row_specs(const std::set<LayerId>* included) {
  std::vector<LayerListRowSpec> rows;
  const auto& collapsed_groups = session().collapsed_layer_groups;
  std::optional<LayerId> background_id;
  if (const auto* background = document_background_layer(); background != nullptr) {
    background_id = background->id();
  }
  const auto append = [&](auto&& self, const std::vector<Layer>& layers, int depth, bool ancestors_visible,
                          LayerLockFlags ancestor_lock_flags) -> void {
    for (auto it = layers.rbegin(); it != layers.rend(); ++it) {
      if (included != nullptr && !included->contains(it->id())) {
        continue;
      }
      const auto is_group = it->kind() == LayerKind::Group;
      // While filtering, shown groups are force-expanded for display only
      // (session collapse state untouched) so matches inside collapsed
      // folders get rows and the expand arrow matches what is shown.
      const auto group_expanded = !is_group || included != nullptr || !collapsed_groups.contains(it->id());
      const auto sibling_index = static_cast<std::size_t>(std::distance(layers.begin(), it.base())) - 1U;
      const auto row_clipped =
          !is_group && it->clipped() && effective_clip_base(layers, sibling_index) != nullptr;
      // The Background (core background_layer, GitHub issue 274) shows one lock badge.
      const auto background_row = depth == 0 && background_id.has_value() && it->id() == *background_id;
      rows.push_back(LayerListRowSpec{nullptr, &*it, depth, ancestors_visible, group_expanded, ancestor_lock_flags,
                                      row_clipped, background_row});
      if (is_group && group_expanded) {
        // Folders pass on their editing locks, not Prevent Auto-Nesting.
        self(self, it->children(), depth + 1, ancestors_visible && it->visible(),
             (ancestor_lock_flags | layer_lock_flags(*it)) & kLayerLockAll);
      }
    }
  };
  append(append, std::as_const(document()).layers(), 0, true, kLayerLockNone);
  return rows;
}

// Opening or closing a folder changes no other row (the issue 859 follow-up): a full rebuild
// constructs, attaches and paints a widget for every layer in the document, so closing one
// page folder of an imported PDF cost as much as opening the whole panel.
bool MainWindow::update_layer_rows_for_folder_toggle() {
  if (layer_list_ == nullptr || updating_layer_list_ || panel_refresh_deferral_depth_ > 0 || !has_active_document() ||
      layer_list_filter_active()) {
    return false;
  }
  const auto started = std::chrono::steady_clock::now();
  const auto& doc = std::as_const(document());
  if (layer_list_needs_arrow_column(doc) != layer_list_arrow_column_) {
    return false;
  }
  const auto item_id = [](const QListWidgetItem& item) {
    return static_cast<LayerId>(item.data(kLayerIdRole).toULongLong());
  };
  auto rows = layer_list_row_specs(nullptr);
  std::set<LayerId> wanted;
  for (const auto& row : rows) {
    wanted.insert(row.layer->id());
  }
  // The rows that stay have to come in the tree's order at the tree's depth, and a row that
  // goes has to name a layer still in the document: then nothing but folders opening and
  // closing happened since the panel was built.
  std::set<LayerId> shown;
  std::size_t next = 0;
  for (int index = 0; index < layer_list_->count(); ++index) {
    auto* item = layer_list_->item(index);
    const auto id = item_id(*item);
    if (!wanted.contains(id)) {
      if (doc.find_layer(id) == nullptr) {
        return false;
      }
      continue;
    }
    while (next < rows.size() && rows[next].layer->id() != id) {
      ++next;
    }
    if (next == rows.size() || item->data(kLayerDepthRole).toInt() != rows[next].depth) {
      return false;
    }
    rows[next].item = item;
    ++next;
    shown.insert(id);
  }

  const auto elapsed_ms = [&started] {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
  };
  const auto active = doc.active_layer_id();
  const auto selected = selected_layer_ids();
  const auto scroll_value = layer_list_->verticalScrollBar() != nullptr ? layer_list_->verticalScrollBar()->value() : 0;
  const auto horizontal_scroll_value =
      layer_list_->horizontalScrollBar() != nullptr ? layer_list_->horizontalScrollBar()->value() : 0;
  updating_layer_list_ = true;
  if (auto* list = dynamic_cast<LayerListWidget*>(layer_list_); list != nullptr) {
    list->cancel_inline_rename();
  }
  QSignalBlocker blocker(layer_list_);
  layer_list_->setUpdatesEnabled(false);

  // Whole runs at a time, from the bottom up.
  int removed = 0;
  for (int last = layer_list_->count() - 1; last >= 0; --last) {
    if (wanted.contains(item_id(*layer_list_->item(last)))) {
      continue;
    }
    int first = last;
    while (first > 0 && !wanted.contains(item_id(*layer_list_->item(first - 1)))) {
      --first;
    }
    layer_list_->model()->removeRows(first, last - first + 1);
    removed += last - first + 1;
    last = first;
  }
  const double removed_ms = elapsed_ms();
  // The rebuild's pass order: every new item in before the first new widget. A run of rows goes
  // in with one insert, since each one updates every row widget there is; assigning an item
  // copies its data and flags without a dataChanged per role.
  std::vector<const LayerListRowSpec*> added;
  for (std::size_t index = 0; index < rows.size(); ++index) {
    auto& row = rows[index];
    if (row.item == nullptr) {
      const auto run_end = std::find_if(rows.begin() + static_cast<std::ptrdiff_t>(index), rows.end(),
                                        [](const LayerListRowSpec& other) { return other.item != nullptr; });
      const auto run = static_cast<int>(std::distance(rows.begin(), run_end)) - static_cast<int>(index);
      layer_list_->model()->insertRows(static_cast<int>(index), run);
      for (auto missing = rows.begin() + static_cast<std::ptrdiff_t>(index); missing != run_end; ++missing) {
        const std::unique_ptr<QListWidgetItem> fresh(make_layer_list_item(*missing, active));
        missing->item = layer_list_->item(static_cast<int>(std::distance(rows.begin(), missing)));
        *missing->item = *fresh;
        added.push_back(&*missing);
      }
    } else if (row.item->data(kLayerIsGroupRole).toBool() &&
               row.item->data(kLayerGroupExpandedRole).toBool() != row.group_expanded) {
      row.item->setData(kLayerGroupExpandedRole, row.group_expanded);
      row.item->setToolTip(layer_list_item_tooltip(row));
      if (auto* widget = layer_list_->itemWidget(row.item); widget != nullptr) {
        if (auto* disclosure = widget->findChild<QToolButton*>(QStringLiteral("layerFolderDisclosureButton"));
            disclosure != nullptr) {
          show_folder_disclosure_state(*disclosure, row.group_expanded);
        }
      }
    }
  }
  // Rows still waiting for their widget (build_deferred_layer_rows) take the arrow with it.
  for (auto& waiting : deferred_layer_rows_) {
    waiting.group_expanded = !session().collapsed_layer_groups.contains(waiting.layer_id);
  }
  const double inserted_ms = elapsed_ms();

  // The selection: what was selected and still shows, with the active layer's row current. An
  // active layer without a row leaves nothing selected, as after a rebuild.
  if (auto* selection_model = layer_list_->selectionModel(); selection_model != nullptr) {
    QItemSelection selection;
    QModelIndex current;
    for (const auto& row : rows) {
      const auto index = layer_list_->indexFromItem(row.item);
      const auto id = row.layer->id();
      if (active.has_value() && *active == id) {
        current = index;
        selection.select(index, index);
      } else if (shown.contains(id) && std::ranges::find(selected, id) != selected.end()) {
        selection.select(index, index);
      }
    }
    if (current.isValid()) {
      selection_model->setCurrentIndex(current, QItemSelectionModel::NoUpdate);
      selection_model->select(selection, QItemSelectionModel::ClearAndSelect);
    } else {
      selection_model->clear();
    }
  }

  // Their widgets: those in and near the view now, the rest on later event-loop turns
  // (build_deferred_layer_rows), so a large folder opens as fast as a small one.
  const auto set_scroll = [](QScrollBar* scroll_bar, int value) {
    if (scroll_bar != nullptr) {
      scroll_bar->setValue(std::clamp(value, scroll_bar->minimum(), scroll_bar->maximum()));
    }
  };
  layer_list_->doItemsLayout();
  set_scroll(layer_list_->verticalScrollBar(), scroll_value);
  const double laid_out_ms = elapsed_ms();
  for (const auto* row : added) {
    deferred_layer_rows_.push_back({QPersistentModelIndex(layer_list_->indexFromItem(row->item)), row->layer->id(),
                                    row->depth, row->ancestors_visible, row->group_expanded,
                                    row->ancestor_lock_flags, row->row_clipped, row->background_row});
  }
  deferred_layer_rows_generation_ = layer_list_rebuild_count_;
  updating_layer_list_ = false;
  if (canvas_ != nullptr) {
    canvas_->set_selected_layer_ids(selected_layer_ids());
  }
  // That pass restyles every row and sizes the list when it builds any; else it is done here.
  const auto rows_waiting = deferred_layer_rows_.size();
  build_deferred_layer_rows(false);
  if (deferred_layer_rows_.size() == rows_waiting) {
    restyle_layer_rows(layer_list_);
    if (auto* list = dynamic_cast<LayerListWidget*>(layer_list_); list != nullptr) {
      list->refresh_row_widths();
    }
  }
  set_scroll(layer_list_->verticalScrollBar(), scroll_value);
  set_scroll(layer_list_->horizontalScrollBar(), horizontal_scroll_value);
  layer_list_->setUpdatesEnabled(true);
  layer_list_->viewport()->update();
  std::ostringstream detail;
  detail << "rows=" << layer_list_->count() << " added=" << added.size() << " removed=" << removed
         << " deferred=" << deferred_layer_rows_.size() << " removed_at=" << removed_ms
         << " inserted_at=" << inserted_ms << " laid_out_at=" << laid_out_ms;
  log_ui_profile("update_layer_rows_for_folder_toggle", elapsed_ms(), detail.str());
  return true;
}

void MainWindow::build_deferred_layer_rows(bool all_rows) {
  if (deferred_layer_rows_.empty()) {
    return;
  }
  if (layer_list_ == nullptr || !has_active_document() || updating_layer_list_ ||
      deferred_layer_rows_generation_ != layer_list_rebuild_count_) {
    deferred_layer_rows_.clear();
    return;
  }
  const auto& doc = std::as_const(document());
  const auto active = doc.active_layer_id();
  const auto edit_target =
      canvas_ != nullptr ? canvas_->layer_edit_target() : CanvasWidget::LayerEditTarget::Content;
  const auto session_layer = live_text_session_layer_id();
  // In view, and half a view above and below it: a short scroll finds its rows built.
  const auto view = layer_list_->viewport()->rect();
  const auto near_view = view.adjusted(0, -view.height() / 2, 0, view.height() / 2);
  const auto started = std::chrono::steady_clock::now();
  const auto elapsed_ms = [&started] {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
  };
  // The rows outside the view are built in passes of a few frames each: every pass lays the
  // list out again, so short passes cost more in all.
  constexpr double kPassBudgetMs = 40.0;
  const auto viewport_width = layer_list_->viewport()->width();
  int built_rows = 0;
  double scan_ms = 0.0;
  const bool updates_were_enabled = layer_list_->updatesEnabled();
  layer_list_->setUpdatesEnabled(false);
  updating_layer_list_ = true;
  bool built_any = false;
  {
    QSignalBlocker blocker(layer_list_);
    const auto build = [&](DeferredLayerRow& waiting) {
      auto* item = waiting.index.isValid() ? layer_list_->itemFromIndex(waiting.index) : nullptr;
      const auto* layer = doc.find_layer(waiting.layer_id);
      waiting.layer_id = 0;  // done, or gone
      if (item == nullptr || layer == nullptr || layer_list_->itemWidget(item) != nullptr ||
          static_cast<LayerId>(item->data(kLayerIdRole).toULongLong()) != layer->id()) {
        return;
      }
      const LayerListRowSpec spec{item, layer, waiting.depth, waiting.ancestors_visible, waiting.group_expanded,
                                  waiting.ancestor_lock_flags, waiting.row_clipped, waiting.background_row};
      auto* row_widget = make_layer_list_row_widget(spec, active, edit_target, session_layer);
      layer_list_->setItemWidget(item, row_widget);
      // The width refresh_row_widths gives a row, without remeasuring every other row.
      const auto height = item->sizeHint().height();
      item->setSizeHint(QSize(std::max(viewport_width, row_widget->minimumSizeHint().width()),
                              height > 0 ? height : std::max(1, row_widget->sizeHint().height())));
      built_any = true;
      ++built_rows;
    };
    // The rows in view always; then, on the passes after the first, the rest in list order.
    // Found before the first is built: a row's place in the view asks for the list's layout, which
    // every built row marks stale, and no row changes its height here.
    std::vector<DeferredLayerRow*> in_view;
    for (auto& waiting : deferred_layer_rows_) {
      auto* item = waiting.index.isValid() ? layer_list_->itemFromIndex(waiting.index) : nullptr;
      if (waiting.layer_id != 0 && item != nullptr && layer_list_->visualItemRect(item).intersects(near_view)) {
        in_view.push_back(&waiting);
      }
    }
    for (auto* waiting : in_view) {
      build(*waiting);
    }
    scan_ms = elapsed_ms();
    if (all_rows) {
      for (auto& waiting : deferred_layer_rows_) {
        if (waiting.layer_id == 0) {
          continue;
        }
        build(waiting);
        if (elapsed_ms() > kPassBudgetMs) {
          break;
        }
      }
    }
    std::erase_if(deferred_layer_rows_, [](const DeferredLayerRow& waiting) { return waiting.layer_id == 0; });
  }
  updating_layer_list_ = false;
  const auto build_ms = elapsed_ms();
  if (built_any) {
    restyle_layer_rows(layer_list_);
    // The whole-list pass (the extents, the row masks under the scroll bars) once the last
    // rows are in; each pass above sized its own rows.
    if (auto* list = dynamic_cast<LayerListWidget*>(layer_list_);
        list != nullptr && deferred_layer_rows_.empty()) {
      list->refresh_row_widths();
    }
  }
  layer_list_->setUpdatesEnabled(updates_were_enabled);
  if (built_any && updates_were_enabled) {
    layer_list_->viewport()->update();
  }
  std::ostringstream detail;
  detail << "built=" << built_rows << " left=" << deferred_layer_rows_.size() << " scan_ms=" << scan_ms
         << " build_ms=" << build_ms;
  log_ui_profile("build_deferred_layer_rows", elapsed_ms(), detail.str());
  if (!deferred_layer_rows_.empty()) {
    QTimer::singleShot(0, this, [this, generation = deferred_layer_rows_generation_] {
      if (generation == layer_list_rebuild_count_) {
        build_deferred_layer_rows(true);
      }
    });
  }
}

QString MainWindow::layer_list_item_tooltip(const LayerListRowSpec& row) const {
  // Customize Layers Panel's "Show row tooltips" (GitHub issue 680): off, rows have none.
  if (!layer_row_options_.tooltips) {
    return {};
  }
  const auto& layer = *row.layer;
  const auto effective_lock_flags = row.ancestor_lock_flags | layer_lock_flags(layer);
  // One line for every lock (GitHub issue 483): "Locked: All", or the partial locks joined.
  // The Background names itself instead of the transparency, position and auto-nest locks it
  // always carries, and adds only an Image lock (#483 follow-up): "Locked: Background, Image".
  QStringList locks;
  if (row.background_row) {
    locks << tr("Background");
    if ((effective_lock_flags & kLayerLockImagePixels) != kLayerLockNone) {
      locks << tr("Image");
    }
  } else if ((effective_lock_flags & kLayerLockAll) == kLayerLockAll) {
    locks << tr("All");
  } else {
    if ((effective_lock_flags & kLayerLockTransparentPixels) != kLayerLockNone) {
      locks << tr("Transparent");
    }
    if ((effective_lock_flags & kLayerLockImagePixels) != kLayerLockNone) {
      locks << tr("Image");
    }
    if ((effective_lock_flags & kLayerLockPosition) != kLayerLockNone) {
      locks << tr("Position");
    }
  }
  if (!row.background_row && (effective_lock_flags & kLayerLockArtboardAutonest) != kLayerLockNone) {
    locks << tr("Auto-nesting");
  }
  const auto lock_line =
      locks.isEmpty() ? QString() : tr("\nLocked: %1").arg(locks.join(tr(", ", "separator between lock names")));
  const auto folder_detail =
      layer.kind() == LayerKind::Group
          ? tr("\nFolder with %1 layers%2")
                .arg(layer_descendant_count(layer))
                .arg(row.group_expanded ? QString() : tr("\nCollapsed"))
          : QString();
  const auto opacity = OpacityValue::from_unit(layer.opacity());
  return (opacity.is_exact() ? tr("%1\n%2 opacity%3%4%5%6%7") : tr("%1\n%2% opacity%3%4%5%6%7"))
      .arg(QString::fromStdString(layer.name()))
      .arg(opacity.is_exact() ? opacity_text(opacity) : QString::number(opacity.percent()))
      .arg(!row.ancestors_visible ? tr("\nHidden by parent folder") : QString())
      .arg(lock_line)
      .arg(layer.mask().has_value() ? tr("\nLayer mask") : QString())
      .arg(folder_detail)
      .arg(row.row_clipped ? tr("\nClipped to the layer below") : QString());
}

// Configures a row's item completely while it is still parentless (the rebuild's pass 1;
// see refresh_layer_list for why nothing may be set on an inserted item).
QListWidgetItem* MainWindow::make_layer_list_item(const LayerListRowSpec& row, std::optional<LayerId> active) {
  const auto& layer = *row.layer;
  const auto is_group = layer.kind() == LayerKind::Group;
  auto* item = new QListWidgetItem(QString::fromStdString(layer.name()));
  item->setData(kLayerIdRole, QVariant::fromValue<qulonglong>(static_cast<qulonglong>(layer.id())));
  item->setData(kLayerDepthRole, row.depth);
  item->setData(kLayerIsGroupRole, is_group);
  item->setData(kLayerGroupExpandedRole, row.group_expanded);
  item->setFlags((item->flags() & ~Qt::ItemIsUserCheckable) | Qt::ItemIsDragEnabled | Qt::ItemIsDropEnabled);
  item->setCheckState(layer.visible() ? Qt::Checked : Qt::Unchecked);
  item->setToolTip(layer_list_item_tooltip(row));
  const auto* smart_filters = layer.smart_filter_stack();
  const auto smart_filters_expanded = !session().collapsed_smart_filters.contains(layer.id());
  const auto smart_filter_row_count =
      smart_filters != nullptr
          ? 1 + (smart_filters_expanded ? static_cast<int>(smart_filters->entries.size()) : 0)
          : 0;
  const auto effect_count = layer.layer_style().effect_count();
  const auto effects_expanded = session().expanded_layer_effects.contains(layer.id());
  const auto effect_row_count =
      effect_count > 0 ? 1 + (effects_expanded ? static_cast<int>(effect_count) : 0) : 0;
  item->setSizeHint(QSize(0, layer_main_row_height(layer_thumbnail_size_, layer_row_options_.compact) +
                                 26 * (smart_filter_row_count + effect_row_count)));
  if (active.has_value() && *active == layer.id()) {
    auto font = item->font();
    font.setBold(true);
    item->setFont(font);
  }
  return item;
}

QWidget* MainWindow::make_layer_list_row_widget(const LayerListRowSpec& pending, std::optional<LayerId> active,
                                                CanvasWidget::LayerEditTarget edit_target,
                                                std::optional<LayerId> session_layer) {
  const auto& layer = *pending.layer;
  auto* item = pending.item;
  const auto depth = pending.depth;
  const auto ancestors_visible = pending.ancestors_visible;
  const auto group_expanded = pending.group_expanded;
  const auto ancestor_lock_flags = pending.ancestor_lock_flags;
  const auto row_clipped = pending.row_clipped;
  auto* row_widget = make_layer_row_widget(layer, item, layer_list_,
                                    [this](const Layer& row_layer) {
                                      return cached_layer_content_thumbnail(row_layer, document().width(),
                                                                            document().height());
                                    },
                                    [this](const Layer& row_layer) {
                                      return cached_layer_mask_thumbnail(row_layer, document().width(),
                                                                         document().height());
                                    },
                                    depth, ancestors_visible, group_expanded, ancestor_lock_flags,
                                    [this](LayerId layer_id, LayerFolderToggleScope scope) {
                                      if (scope == LayerFolderToggleScope::All) {
                                        toggle_all_layer_folders_expanded(layer_id);
                                      } else {
                                        toggle_layer_folder_expanded(
                                            layer_id, scope == LayerFolderToggleScope::Branch);
                                      }
                                    },
                                    [this](LayerId layer_id, bool linked) {
      if (auto* layer = document().find_layer(layer_id); layer != nullptr && layer->mask().has_value()) {
        document().set_active_layer(layer_id);
        set_active_layer_mask_linked(linked, MaskCommandScope::ActiveLayer);
      }
    },
                                    active.has_value() && *active == layer.id() &&
                                        edit_target == CanvasWidget::LayerEditTarget::Content,
                                    active.has_value() && *active == layer.id() &&
                                        edit_target == CanvasWidget::LayerEditTarget::Mask,
                                    active.has_value() && *active == layer.id() &&
                                        edit_target == CanvasWidget::LayerEditTarget::SmartFilterMask,
                                    smart_filter_mask_document_editing_supported(
                                        document().width(), document().height()),
                                    [this](LayerId layer_id) {
      if (!has_active_document()) {
        return;
      }
      if (document().find_layer(layer_id) == nullptr) {
        return;
      }
      // Badge clicks: the row is under the pointer, so the list must not scroll
      // (GitHub issue 266).
      const auto selected = selected_layer_ids();
      if (std::find(selected.begin(), selected.end(), layer_id) != selected.end())
        select_layers_in_layer_list(selected, layer_id, true);
      else reveal_layer_in_layer_list(layer_id, true);
      if (document().active_layer_id() != layer_id) document().set_active_layer(layer_id);
      edit_active_layer_style();
    },
                                    [this](LayerId layer_id) {
      if (!has_active_document() || document().find_layer(layer_id) == nullptr) {
        return;
      }
      reveal_layer_in_layer_list(layer_id, true);
      if (document().active_layer_id() != layer_id) {
        document().set_active_layer(layer_id);
      }
      open_smart_object_contents();
    },
                                    [this](LayerId layer_id) {
      if (!has_active_document() || document().find_layer(layer_id) == nullptr) {
        return;
      }
      const auto selected = selected_layer_ids();
      if (std::find(selected.begin(), selected.end(), layer_id) != selected.end())
        select_layers_in_layer_list(selected, layer_id, true);
      else reveal_layer_in_layer_list(layer_id, true);
      if (document().active_layer_id() != layer_id) document().set_active_layer(layer_id);
      edit_active_shape_appearance();
    },
                                    row_clipped,
                                    [this](LayerId layer_id) {
      if (!has_active_document() || document().find_layer(layer_id) == nullptr) {
        return;
      }
      reveal_layer_in_layer_list(layer_id, true);
      if (document().active_layer_id() != layer_id) {
        document().set_active_layer(layer_id);
      }
      toggle_active_layer_clipping();
    },
                                    [this](LayerId layer_id, bool enabled) {
      set_smart_filter_stack_enabled(layer_id, enabled);
    },
                                    [this](LayerId layer_id, std::size_t execution_index,
                                           bool enabled) {
      set_smart_filter_enabled(layer_id, execution_index, enabled);
    },
                                    [this](LayerId layer_id, std::size_t execution_index) {
      edit_smart_filter(layer_id, execution_index);
    },
                                    [this](LayerId layer_id, std::size_t execution_index) {
      duplicate_smart_filter(layer_id, execution_index);
    },
                                    [this](LayerId layer_id, std::size_t execution_index,
                                           int visual_direction) {
      move_smart_filter(layer_id, execution_index, visual_direction);
    },
                                    [this](LayerId layer_id, std::size_t execution_index) {
      delete_smart_filter(layer_id, execution_index);
    },
                                    [this](LayerId layer_id) { delete_smart_filter_stack(layer_id); },
                                    active.has_value() && *active == layer.id() &&
                                        edit_target == CanvasWidget::LayerEditTarget::VectorMask,
                                    QSize(document().width(), document().height()),
                                    [this](const Layer& row_layer) {
                                      return layer_thumbnail_crop(row_layer);
                                    },
                                    pending.background_row,
                                    [this](LayerId layer_id, bool visible) {
                                      set_layer_effects_visible(layer_id, visible);
                                    },
                                    [this](LayerId layer_id, LayerStyleEffect effect, std::size_t index,
                                           bool enabled) {
                                      set_layer_effect_enabled(layer_id, effect, index, enabled);
                                    },
                                    [this](LayerId layer_id, LayerStyleEffect effect, std::size_t index) {
                                      edit_layer_effect(layer_id, effect, index);
                                    },
                                    session().expanded_layer_effects.contains(layer.id()),
                                    [this](LayerId layer_id) { toggle_layer_effects_expanded(layer_id); },
                                    !session().collapsed_smart_filters.contains(layer.id()),
                                    [this](LayerId layer_id) { toggle_layer_smart_filters_expanded(layer_id); },
                                    layer_thumbnail_size_, layer_list_arrow_column_,
                                    [this](LayerId layer_id, bool linked) {
      if (auto* layer = document().find_layer(layer_id); layer != nullptr && layer->vector_mask() != nullptr) {
        document().set_active_layer(layer_id);
        set_active_layer_vector_mask_linked(linked, MaskCommandScope::ActiveLayer);
      }
    },
                                    [this] {
      if (has_active_document()) {
        layer_from_background();
      }
    },
                                    // Most layers have no link group: only linked ones walk the tree.
                                    layer.link_group() != 0U &&
                                        effective_link_group(std::as_const(document()).layers(), layer.id()) != 0U,
                                    [this](LayerId layer_id) {
      if (!has_active_document() || preview_dialog_edit_locked()) {
        return;
      }
      const auto ids = linked_layer_ids(std::as_const(document()).layers(), layer_id);
      if (ids.empty()) {
        return;
      }
      finish_active_text_editor();
      // A badge click: the row is under the pointer, so the list keeps its scroll (issue 266).
      select_layers_in_layer_list(ids, layer_id, true);
      refresh_options_bar();
    },
                                    layer_row_options_.compact,
                                    layer_row_options_.color_style == LayerRowColorStyle::WholeRow,
                                    ancestors_visible ? nullptr : nearest_hidden_ancestor_folder(layer.id()));
  if (session_layer == layer.id() && layer_is_text(layer)) {
    // The content tile above came without the badge; the tooltip has to agree.
    if (auto* thumbnail = row_widget->findChild<QLabel*>(QStringLiteral("layerContentThumbnail"));
        thumbnail != nullptr) {
      thumbnail->setProperty(kLayerContentThumbnailFontBadgeHiddenProperty, true);
      thumbnail->setToolTip(layer_content_thumbnail_tooltip(layer, false));
    }
  }
  return row_widget;
}

// Duplicate Layer adds rows without rebuilding the others (GitHub issue 402): a full
// rebuild constructs and attaches every row widget, about a millisecond per row, so
// holding Ctrl+J slowed down as the stack grew. The copies must be one contiguous run
// of non-folder layers directly above an existing row; the rows around them are
// unchanged by the insert as long as no clipping run is involved, so anything else
// (folders, clipping, the name filter, rows hidden in collapsed folders) returns false
// and the caller rebuilds.
bool MainWindow::insert_duplicated_layer_rows(const std::vector<LayerId>& copy_ids_top_to_bottom) {
  if (layer_list_ == nullptr || updating_layer_list_ || !has_active_document() ||
      copy_ids_top_to_bottom.empty()) {
    return false;
  }
  if (layer_list_filter_active()) {
    return false;
  }
  const auto started = std::chrono::steady_clock::now();
  const auto& doc = std::as_const(document());
  // The first folder in a document moves every row's thumbnail column (#386 follow-up).
  if (layer_list_needs_arrow_column(doc) != layer_list_arrow_column_) {
    return false;
  }
  const auto location = find_layer_location(doc.layers(), copy_ids_top_to_bottom.back());
  if (!location.has_value()) {
    return false;
  }
  const auto& siblings = *location->siblings;
  const auto bottom_index = location->index;
  const auto run = copy_ids_top_to_bottom.size();
  if (bottom_index == 0 || bottom_index + run > siblings.size()) {
    return false;
  }
  // The copies sit at bottom_index .. bottom_index + run - 1, bottom to top.
  for (std::size_t offset = 0; offset < run; ++offset) {
    const auto& copy = siblings[bottom_index + offset];
    if (copy.id() != copy_ids_top_to_bottom[run - 1 - offset] || copy.kind() == LayerKind::Group ||
        copy.clipped()) {
      return false;
    }
  }
  if (bottom_index + run < siblings.size() && siblings[bottom_index + run].clipped()) {
    return false;
  }
  auto* below_item = layer_row_item(*layer_list_, siblings[bottom_index - 1].id());
  if (below_item == nullptr) {
    return false;
  }
  // Ancestors outermost first: the rebuild's visibility and lock inheritance.
  std::vector<LayerId> ancestor_ids;
  if (!collect_layer_ancestor_groups(doc.layers(), copy_ids_top_to_bottom.back(), ancestor_ids)) {
    return false;
  }
  std::reverse(ancestor_ids.begin(), ancestor_ids.end());
  const auto depth = static_cast<int>(ancestor_ids.size());
  if (below_item->data(kLayerDepthRole).toInt() != depth) {
    return false;
  }
  struct AncestorRow {
    LayerListRowSpec spec;
    QListWidgetItem* item{nullptr};
  };
  std::vector<AncestorRow> ancestor_rows;
  bool ancestors_visible = true;
  LayerLockFlags ancestor_lock_flags = kLayerLockNone;
  for (std::size_t level = 0; level < ancestor_ids.size(); ++level) {
    const auto* ancestor = doc.find_layer(ancestor_ids[level]);
    auto* item = ancestor != nullptr ? layer_row_item(*layer_list_, ancestor->id()) : nullptr;
    if (item == nullptr) {
      return false;
    }
    // A folder's own row is never clipped, and only an open folder shows child rows.
    ancestor_rows.push_back(AncestorRow{
        LayerListRowSpec{nullptr, ancestor, static_cast<int>(level), ancestors_visible, true,
                         ancestor_lock_flags, false, false},
        item});
    ancestors_visible = ancestors_visible && ancestor->visible();
    ancestor_lock_flags = (ancestor_lock_flags | layer_lock_flags(*ancestor)) & kLayerLockAll;
  }
  std::optional<LayerId> background_id;
  if (const auto* background = document_background_layer(); background != nullptr) {
    background_id = background->id();
  }

  const auto scroll_value = layer_list_->verticalScrollBar() != nullptr ? layer_list_->verticalScrollBar()->value() : 0;
  const auto horizontal_scroll_value =
      layer_list_->horizontalScrollBar() != nullptr ? layer_list_->horizontalScrollBar()->value() : 0;
  updating_layer_list_ = true;
  if (auto* list = dynamic_cast<LayerListWidget*>(layer_list_); list != nullptr) {
    list->cancel_inline_rename();
  }
  QSignalBlocker blocker(layer_list_);
  layer_list_->setUpdatesEnabled(false);
  const auto active = doc.active_layer_id();
  const auto edit_target =
      canvas_ != nullptr ? canvas_->layer_edit_target() : CanvasWidget::LayerEditTarget::Content;
  // The rebuild's pass order on a small scale: configure the parentless items, insert
  // them all, then attach the row widgets.
  std::vector<LayerListRowSpec> rows;
  rows.reserve(run);
  for (std::size_t offset = run; offset-- > 0;) {
    const auto& copy = siblings[bottom_index + offset];
    LayerListRowSpec row{nullptr, &copy, depth, ancestors_visible, true, ancestor_lock_flags, false,
                         depth == 0 && background_id.has_value() && copy.id() == *background_id};
    row.item = make_layer_list_item(row, active);
    rows.push_back(row);
  }
  const auto first_row = layer_list_->row(below_item);
  for (std::size_t index = 0; index < rows.size(); ++index) {
    layer_list_->insertItem(first_row + static_cast<int>(index), rows[index].item);
  }
  const auto session_layer = live_text_session_layer_id();
  for (const auto& row : rows) {
    layer_list_->setItemWidget(row.item, make_layer_list_row_widget(row, active, edit_target, session_layer));
  }
  // The old active row still frames its edit target.
  update_layer_target_styles(layer_list_, active, edit_target);
  // What the rebuild derives from the whole tree: the bold active item, the folders'
  // layer counts in their tooltips, and the current row.
  int active_row = -1;
  for (int index = 0; index < layer_list_->count(); ++index) {
    auto* item = layer_list_->item(index);
    const auto id = static_cast<LayerId>(item->data(kLayerIdRole).toULongLong());
    const bool bold = active.has_value() && *active == id;
    if (bold) {
      active_row = index;
    }
    if (item->font().bold() != bold) {
      auto font = item->font();
      font.setBold(bold);
      item->setFont(font);
    }
  }
  for (const auto& ancestor : ancestor_rows) {
    ancestor.item->setToolTip(layer_list_item_tooltip(ancestor.spec));
  }
  if (auto* selection_model = layer_list_->selectionModel(); selection_model != nullptr) {
    if (active_row >= 0) {
      selection_model->setCurrentIndex(layer_list_->model()->index(active_row, 0),
                                       QItemSelectionModel::ClearAndSelect);
    } else {
      selection_model->clear();
    }
  }
  updating_layer_list_ = false;
  if (canvas_ != nullptr) {
    canvas_->set_selected_layer_ids(selected_layer_ids());
  }
  restyle_layer_rows(layer_list_);
  if (auto* list = dynamic_cast<LayerListWidget*>(layer_list_); list != nullptr) {
    list->refresh_row_widths();
  }
  if (auto* scroll_bar = layer_list_->verticalScrollBar(); scroll_bar != nullptr) {
    scroll_bar->setValue(std::clamp(scroll_value, scroll_bar->minimum(), scroll_bar->maximum()));
  }
  if (auto* scroll_bar = layer_list_->horizontalScrollBar(); scroll_bar != nullptr) {
    scroll_bar->setValue(std::clamp(horizontal_scroll_value, scroll_bar->minimum(), scroll_bar->maximum()));
  }
  layer_list_->setUpdatesEnabled(true);
  layer_list_->viewport()->update();
  refresh_paths_panel();
  std::ostringstream detail;
  detail << "rows=" << layer_list_->count() << " inserted=" << rows.size();
  log_ui_profile("insert_duplicated_layer_rows",
                 std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count(),
                 detail.str());
  return true;
}

bool MainWindow::replace_layer_row_in_place(LayerId id) {
  if (layer_list_ == nullptr || updating_layer_list_ || panel_refresh_deferral_depth_ > 0 ||
      !has_active_document() || layer_list_filter_active()) {
    return false;
  }
  const auto started = std::chrono::steady_clock::now();
  const auto& doc = std::as_const(document());
  if (layer_list_needs_arrow_column(doc) != layer_list_arrow_column_) {
    return false;
  }
  auto* item = layer_row_item(*layer_list_, id);
  const auto location = find_layer_location(doc.layers(), id);
  if (item == nullptr || !location.has_value()) {
    return false;
  }
  const auto& siblings = *location->siblings;
  const auto index = location->index;
  const auto& layer = siblings[index];
  if (layer.kind() == LayerKind::Group) {
    return false;
  }
  // Every row must still name a layer in the document and the rows around this one must be
  // its neighbours: then nothing was added, removed or moved since the panel was built.
  for (int row = 0; row < layer_list_->count(); ++row) {
    const auto row_id = static_cast<LayerId>(layer_list_->item(row)->data(kLayerIdRole).toULongLong());
    if (doc.find_layer(row_id) == nullptr) {
      return false;
    }
  }
  const auto row_index = layer_list_->row(item);
  const auto row_id_at = [this](int row) -> std::optional<LayerId> {
    if (row < 0 || row >= layer_list_->count()) {
      return std::nullopt;
    }
    return static_cast<LayerId>(layer_list_->item(row)->data(kLayerIdRole).toULongLong());
  };
  // The sibling above shows directly above unless it is a folder (its rows end above this one);
  // the sibling below always shows directly below, since this layer has no rows of its own.
  if (index + 1 < siblings.size() && siblings[index + 1].kind() != LayerKind::Group &&
      row_id_at(row_index - 1) != siblings[index + 1].id()) {
    return false;
  }
  if (index > 0 && row_id_at(row_index + 1) != siblings[index - 1].id()) {
    return false;
  }
  // Ancestors outermost first: the rebuild's visibility and lock inheritance.
  std::vector<LayerId> ancestor_ids;
  if (!collect_layer_ancestor_groups(doc.layers(), id, ancestor_ids)) {
    return false;
  }
  std::reverse(ancestor_ids.begin(), ancestor_ids.end());
  const auto depth = static_cast<int>(ancestor_ids.size());
  if (item->data(kLayerDepthRole).toInt() != depth) {
    return false;
  }
  bool ancestors_visible = true;
  LayerLockFlags ancestor_lock_flags = kLayerLockNone;
  for (const auto ancestor_id : ancestor_ids) {
    const auto* ancestor = doc.find_layer(ancestor_id);
    if (ancestor == nullptr) {
      return false;
    }
    ancestors_visible = ancestors_visible && ancestor->visible();
    ancestor_lock_flags = (ancestor_lock_flags | layer_lock_flags(*ancestor)) & kLayerLockAll;
  }
  std::optional<LayerId> background_id;
  if (const auto* background = document_background_layer(); background != nullptr) {
    background_id = background->id();
  }
  LayerListRowSpec row{nullptr,
                       &layer,
                       depth,
                       ancestors_visible,
                       true,
                       ancestor_lock_flags,
                       layer.clipped() && effective_clip_base(siblings, index) != nullptr,
                       depth == 0 && background_id.has_value() && id == *background_id};
  const auto active = doc.active_layer_id();
  const auto edit_target =
      canvas_ != nullptr ? canvas_->layer_edit_target() : CanvasWidget::LayerEditTarget::Content;

  const auto scroll_value = layer_list_->verticalScrollBar() != nullptr ? layer_list_->verticalScrollBar()->value() : 0;
  const auto horizontal_scroll_value =
      layer_list_->horizontalScrollBar() != nullptr ? layer_list_->horizontalScrollBar()->value() : 0;
  updating_layer_list_ = true;
  if (auto* list = dynamic_cast<LayerListWidget*>(layer_list_); list != nullptr) {
    list->cancel_inline_rename();
  }
  QSignalBlocker blocker(layer_list_);
  // The existing item keeps its place and its selection; it takes what a fresh item for the
  // layer would carry (the rebuild's pass 1 on one parentless item), then a new row widget.
  std::unique_ptr<QListWidgetItem> fresh(make_layer_list_item(row, active));
  item->setText(fresh->text());
  item->setToolTip(fresh->toolTip());
  item->setCheckState(fresh->checkState());
  item->setFont(fresh->font());
  item->setSizeHint(fresh->sizeHint());
  for (const auto role : {kLayerIdRole, kLayerDepthRole, kLayerIsGroupRole, kLayerGroupExpandedRole}) {
    item->setData(role, fresh->data(role));
  }
  row.item = item;
  layer_list_->setItemWidget(item, make_layer_list_row_widget(row, active, edit_target, live_text_session_layer_id()));
  update_layer_target_styles(layer_list_, active, edit_target);
  updating_layer_list_ = false;
  restyle_layer_rows(layer_list_);
  if (auto* list = dynamic_cast<LayerListWidget*>(layer_list_); list != nullptr) {
    list->refresh_row_widths();
  }
  if (auto* scroll_bar = layer_list_->verticalScrollBar(); scroll_bar != nullptr) {
    scroll_bar->setValue(std::clamp(scroll_value, scroll_bar->minimum(), scroll_bar->maximum()));
  }
  if (auto* scroll_bar = layer_list_->horizontalScrollBar(); scroll_bar != nullptr) {
    scroll_bar->setValue(std::clamp(horizontal_scroll_value, scroll_bar->minimum(), scroll_bar->maximum()));
  }
  ++layer_row_replace_count_;
  std::ostringstream detail;
  detail << "rows=" << layer_list_->count();
  log_ui_profile("replace_layer_row_in_place",
                 std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count(),
                 detail.str());
  return true;
}

std::optional<Rect> MainWindow::layer_thumbnail_crop(const Layer& layer) const {
  // The alpha scan behind the crop is revision-cached in core
  // (visible_alpha_local_bounds), so this stays cheap per rebuild. A crop
  // change always rides a render-revision bump (pixels, bounds, or mask), so
  // the pixmap cache below needs no extra key; the preference toggle clears
  // that cache outright.
  if (!zoom_layer_thumbnails_to_content_) {
    return std::nullopt;
  }
  return layer_thumbnail_content_crop(layer);
}

QPixmap MainWindow::cached_layer_content_thumbnail(const Layer& layer, int document_width,
                                                   int document_height) {
  auto& entry = layer_thumbnail_cache_[layer.id()];
  entry.retire_for_extent(document_width, document_height);
  // Render revision, not content: thumbnails are document-positioned and a
  // pure move bumps only the render revision.
  const auto revision = layer.render_revision();
  const bool font_badge = !layer_is_text(layer) || live_text_session_layer_id() != layer.id();
  if (entry.content.isNull() || entry.content_render_revision != revision || entry.content_font_badge != font_badge) {
    entry.content = layer_content_thumbnail(layer, document_width, document_height,
                                            layer_thumbnail_crop(layer), font_badge,
                                            layer_thumbnail_tile_size(layer_thumbnail_size_));
    entry.content_render_revision = revision;
    entry.content_font_badge = font_badge;
  }
  return entry.content;
}

QPixmap MainWindow::cached_layer_mask_thumbnail(const Layer& layer, int document_width,
                                                int document_height) {
  if (!layer.mask().has_value()) {
    return {};
  }
  auto& entry = layer_thumbnail_cache_[layer.id()];
  entry.retire_for_extent(document_width, document_height);
  // Render revision: the mask tile maps mask.bounds through document space,
  // and a linked mask translates without a content bump.
  const auto revision = layer.render_revision();
  if (entry.mask.isNull() || entry.mask_render_revision != revision) {
    const auto tile_size = layer_mask_thumbnail_tile_size(layer_thumbnail_size_);
    entry.mask = layer_mask_thumbnail(
        layer, document_width, document_height,
        raster_mask_thumbnail_crop(layer, layer_thumbnail_crop(layer), document_width, document_height, tile_size),
        tile_size);
    entry.mask_render_revision = revision;
  }
  return entry.mask;
}

void MainWindow::park_layer_thumbnail_cache(std::int64_t session_id) {
  if (!layer_thumbnail_cache_.empty()) {
    parked_layer_thumbnail_caches_[session_id] = std::exchange(layer_thumbnail_cache_, {});
  }
}

void MainWindow::restore_layer_thumbnail_cache(std::int64_t session_id) {
  layer_thumbnail_cache_.clear();
  if (const auto parked = parked_layer_thumbnail_caches_.find(session_id);
      parked != parked_layer_thumbnail_caches_.end()) {
    layer_thumbnail_cache_ = std::move(parked->second);
    parked_layer_thumbnail_caches_.erase(parked);
  }
}

void MainWindow::clear_all_layer_thumbnail_caches() {
  layer_thumbnail_cache_.clear();
  parked_layer_thumbnail_caches_.clear();
}

void MainWindow::refresh_layer_thumbnails() {
  const auto started = std::chrono::steady_clock::now();
  if (layer_list_ == nullptr || !has_active_document()) {
    return;
  }
  const auto& doc = document();
  // Thumbnails preview a layer inside the document rect, so a canvas resize
  // reshapes them even for a layer whose own revision never moved.
  const QSize document_size(doc.width(), doc.height());
  const auto extent_changed = document_size != layer_thumbnail_extent_;
  layer_thumbnail_extent_ = document_size;
  int content_refreshed = 0;
  int content_skipped = 0;
  int mask_refreshed = 0;
  int mask_skipped = 0;
  const auto session_layer = live_text_session_layer_id();
  std::set<LayerId> live_layer_ids;
  for (int row_index = 0; row_index < layer_list_->count(); ++row_index) {
    auto* item = layer_list_->item(row_index);
    if (item == nullptr) {
      continue;
    }
    const auto layer_id = static_cast<LayerId>(item->data(kLayerIdRole).toULongLong());
    live_layer_ids.insert(layer_id);
    const auto* layer = doc.find_layer(layer_id);
    auto* row = layer_list_->itemWidget(item);
    if (layer == nullptr || row == nullptr) {
      continue;
    }
    if (auto* details = row->findChild<QLabel*>(QStringLiteral("layerRowDetails")); details != nullptr) {
      auto text = layer_row_details_text(*layer, details->property(kLayerRowDetailsClippedProperty).toBool());
      if (details->text() != text) {
        details->setText(text);
      }
    }
    const auto revision = static_cast<qulonglong>(layer->render_revision());
    if (auto* thumbnail = row->findChild<QLabel*>(QStringLiteral("layerContentThumbnail")); thumbnail != nullptr &&
        (layer->kind() == LayerKind::Pixel || layer_is_text(*layer))) {
      const bool font_badge_hidden = layer_is_text(*layer) && session_layer == layer_id;
      if (extent_changed || thumbnail->property(kLayerContentThumbnailRevisionProperty).toULongLong() != revision ||
          thumbnail->property(kLayerContentThumbnailFontBadgeHiddenProperty).toBool() != font_badge_hidden) {
        thumbnail->setPixmap(cached_layer_content_thumbnail(*layer, doc.width(), doc.height()));
        thumbnail->setProperty(kLayerContentThumbnailRevisionProperty, QVariant::fromValue<qulonglong>(revision));
        if (layer_is_text(*layer)) {
          thumbnail->setProperty(kLayerContentThumbnailFontBadgeHiddenProperty, font_badge_hidden);
          thumbnail->setToolTip(layer_content_thumbnail_tooltip(*layer, !font_badge_hidden));
        }
        ++content_refreshed;
      } else {
        ++content_skipped;
      }
    }
    if (auto* mask_thumbnail = row->findChild<QLabel*>(QStringLiteral("layerMaskThumbnail"));
        mask_thumbnail != nullptr && layer->mask().has_value()) {
      if (extent_changed ||
          mask_thumbnail->property(kLayerMaskThumbnailRevisionProperty).toULongLong() != revision) {
        mask_thumbnail->setPixmap(cached_layer_mask_thumbnail(*layer, doc.width(), doc.height()));
        mask_thumbnail->setProperty(kLayerMaskThumbnailRevisionProperty, QVariant::fromValue<qulonglong>(revision));
        ++mask_refreshed;
      } else {
        ++mask_skipped;
      }
    }
    // Pen, path-tool and Mask Properties edits redraw the mask's coverage: its preview
    // follows (it stayed as drawn when the row was built).
    if (auto* vector_mask_thumbnail = row->findChild<QLabel*>(QStringLiteral("layerVectorMaskThumbnail"));
        vector_mask_thumbnail != nullptr && layer->vector_mask() != nullptr) {
      if (extent_changed ||
          vector_mask_thumbnail->property(kLayerMaskThumbnailRevisionProperty).toULongLong() != revision) {
        vector_mask_thumbnail->setPixmap(layer_vector_mask_thumbnail(
            *layer->vector_mask(), doc.width(), doc.height(),
            vector_mask_thumbnail_crop(),
            vector_mask_thumbnail->width() - 2));
        vector_mask_thumbnail->setProperty(kLayerMaskThumbnailRevisionProperty,
                                           QVariant::fromValue<qulonglong>(revision));
        ++mask_refreshed;
      } else {
        ++mask_skipped;
      }
    }
  }
  // Collapsed folders keep their children out of the list; only prune cache
  // entries whose layer no longer exists in the document at all.
  std::erase_if(layer_thumbnail_cache_, [&](const auto& cache_entry) {
    return !live_layer_ids.contains(cache_entry.first) && doc.find_layer(cache_entry.first) == nullptr;
  });
  const auto elapsed = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
  std::ostringstream detail;
  detail << "content_refreshed=" << content_refreshed << " content_skipped=" << content_skipped
         << " mask_refreshed=" << mask_refreshed << " mask_skipped=" << mask_skipped;
  log_ui_profile("refresh_layer_thumbnails", elapsed, detail.str());
}

void MainWindow::refresh_layer_controls() {
  if (panel_refresh_deferral_depth_ > 0) {
    deferred_layer_controls_refresh_ = true;
    return;
  }
  const UiProfileScope profile_scope("refresh_layer_controls");
  refresh_merge_visible_action_state();
  refresh_layer_visibility_action_text();
  sync_text_character_dialog_from_editor();
  sync_text_options_from_active_layer();
  sync_text_alignment_buttons_from_editor();
  refresh_convert_for_smart_filters_action_state();
  refresh_smart_object_action_states();
  refresh_reset_rotation_skew_action_state();
  refresh_add_layer_mask_button_state();
  refresh_mask_properties_action_states();
  refresh_layer_styles_button_state();
  refresh_layer_link_action_states();
  refresh_flip_text_on_path_action_state();
  if (canvas_ != nullptr) {
    // The path overlay outlines every panel-selected shape layer.
    canvas_->set_panel_selected_layer_ids(has_active_document() ? selected_or_active_layer_ids()
                                                                : std::vector<LayerId>{});
    canvas_->refresh_painted_pixel_outline();  // it follows the active layer
  }
  sync_vector_shape_size_spins();  // the W / H readouts follow the active shape
  sync_layer_size_fields();  // and the layer rows the selected layers (GitHub issue 693)
  if (paths_panel_ != nullptr) {
    paths_panel_->refresh_action_states();  // Fill/Stroke Path follow the active layer
  }
  if (!updating_layer_controls_) {
    finish_pending_shape_appearance_edit();
    finish_pending_layer_opacity_edit();
    finish_pending_layer_fill_opacity_edit();
    finish_pending_layer_blend_edit();
    // Another document or layer while the blend list is open: put the modes back.
    if (layer_blend_preview_.has_value() && !layer_blend_preview_matches_active()) {
      cancel_layer_blend_preview();
    }
  }
  // The stay-open Shape Appearance window follows the selection, the document and history.
  sync_shape_appearance_panel();
  updating_layer_controls_ = true;
  const auto reset = [this] {
    if (visible_check_ != nullptr) {
      visible_check_->setChecked(true);
    }
    if (opacity_spin_ != nullptr) {
      opacity_spin_->set_opacity(OpacityValue{});
    }
    if (fill_opacity_spin_ != nullptr) {
      fill_opacity_spin_->setValue(100);
      fill_opacity_spin_->setEnabled(false);
    }
    if (blend_combo_ != nullptr) {
      set_blend_mode_pass_through_offered(blend_combo_, false);
      set_non_photoshop_blend_modes_offered(blend_combo_, {});
      blend_combo_->setCurrentIndex(0);
    }
    set_layer_lock_control_state(lock_transparent_pixels_button_, false, false, tr("Lock transparent pixels"));
    set_layer_lock_control_state(lock_image_pixels_button_, false, false, tr("Lock image pixels"));
    set_layer_lock_control_state(lock_position_button_, false, false, tr("Lock position"));
    set_layer_lock_control_state(lock_all_button_, false, false, tr("Lock all"));
    if (layer_prevent_auto_nesting_action_ != nullptr) {
      layer_prevent_auto_nesting_action_->setChecked(false);
    }
    if (layer_lock_transparent_pixels_action_ != nullptr) {
      layer_lock_transparent_pixels_action_->setChecked(false);
    }
    if (layer_blending_options_action_ != nullptr) {
      layer_blending_options_action_->setEnabled(false);
    }
    if (layer_style_presets_action_ != nullptr) {
      layer_style_presets_action_->setEnabled(false);
    }
    refresh_layer_style_action_states();
    refresh_combine_shapes_action_states();
    refresh_layer_alignment_action_states();
    if (layer_rasterize_action_ != nullptr) {
      layer_rasterize_action_->setEnabled(false);
    }
    if (layer_rasterize_layer_style_action_ != nullptr) {
      layer_rasterize_layer_style_action_->setEnabled(false);
    }
    if (delete_layer_mask_action_ != nullptr) {
      delete_layer_mask_action_->setEnabled(false);
    }
    if (link_layer_mask_action_ != nullptr) {
      link_layer_mask_action_->setEnabled(false);
      link_layer_mask_action_->setChecked(true);
    }
    if (disable_layer_mask_action_ != nullptr) {
      disable_layer_mask_action_->setEnabled(false);
      disable_layer_mask_action_->setChecked(false);
    }
    if (invert_layer_mask_action_ != nullptr) {
      invert_layer_mask_action_->setEnabled(false);
    }
    if (apply_layer_mask_action_ != nullptr) {
      apply_layer_mask_action_->setEnabled(false);
    }
    refresh_layer_clipping_action_state();
    if (edit_layer_mask_action_ != nullptr) {
      edit_layer_mask_action_->setEnabled(false);
      edit_layer_mask_action_->setChecked(false);
    }
    if (mask_overlay_action_ != nullptr) {
      mask_overlay_action_->setEnabled(false);
      mask_overlay_action_->setChecked(false);
    }
    if (view_layer_mask_action_ != nullptr) {
      view_layer_mask_action_->setEnabled(false);
      view_layer_mask_action_->setChecked(false);
    }
    if (mask_edit_mode_chip_ != nullptr) {
      mask_edit_mode_chip_->setVisible(false);
    }
  };

  if (!has_active_document()) {
    reset();
    updating_layer_controls_ = false;
    refresh_document_info();
    return;
  }

  const auto& doc = document();
  const auto active = doc.active_layer_id();
  if (!active.has_value()) {
    reset();
    updating_layer_controls_ = false;
    refresh_document_info();
    return;
  }

  const auto* layer = doc.find_layer(*active);
  if (layer == nullptr) {
    reset();
    updating_layer_controls_ = false;
    refresh_document_info();
    return;
  }

  if (opacity_spin_ != nullptr) {
    opacity_spin_->set_opacity(OpacityValue::from_unit(layer->opacity()));
  }
  const bool fill_enabled = layer->kind() != LayerKind::Group;
  if (fill_opacity_spin_ != nullptr) {
    fill_opacity_spin_->setValue(static_cast<int>(std::round(layer->fill_opacity() * 100.0F)));
    fill_opacity_spin_->setEnabled(fill_enabled);
  }
  if (visible_check_ != nullptr) {
    visible_check_->setChecked(layer->visible());
  }
  if (blend_combo_ != nullptr) {
    // Pass Through is a folder's own mode (GitHub issue 235), offered only for one.
    set_blend_mode_pass_through_offered(blend_combo_, layer->kind() == LayerKind::Group);
    enable_blend_mode_items_for_depth(blend_combo_, std::as_const(document()).color_state().bit_depth);
    // An open list's preview shows on the layer; the combo keeps the layer's own mode.
    auto blend_mode = layer->blend_mode();
    if (layer_blend_preview_.has_value()) {
      for (const auto& [id, original] : layer_blend_preview_->originals) {
        if (id == layer->id()) {
          blend_mode = original;
        }
      }
    }
    // Paint.NET's modes show only while a selected layer uses one (GitHub issue 379);
    // an open list's preview keeps the modes the layers had when it opened.
    std::vector<BlendMode> in_use{blend_mode};
    for (const auto id : selected_or_active_layer_ids()) {
      if (const auto* selected = doc.find_layer(id); selected != nullptr) {
        in_use.push_back(selected->blend_mode());
      }
    }
    if (layer_blend_preview_.has_value()) {
      for (const auto& [id, original] : layer_blend_preview_->originals) {
        in_use.push_back(original);
      }
    }
    set_non_photoshop_blend_modes_offered(blend_combo_, in_use);
    const auto blend_value = static_cast<int>(blend_mode);
    const auto index = blend_combo_->findData(blend_value);
    blend_combo_->setCurrentIndex(index >= 0 ? index : 0);
  }
  const auto ids_for_lock_controls = selected_or_active_layer_ids();
  const auto lock_state_for_flag = [this, &ids_for_lock_controls](LayerLockFlags flag) {
    bool any = false;
    bool all = !ids_for_lock_controls.empty();
    for (const auto id : ids_for_lock_controls) {
      const auto* selected_layer = document().find_layer(id);
      const bool locked = selected_layer != nullptr && (layer_lock_flags(*selected_layer) & flag) == flag;
      any = any || locked;
      all = all && locked;
    }
    return std::pair<bool, bool>{all, any && !all};
  };
  const auto [transparent_all, transparent_mixed] = lock_state_for_flag(kLayerLockTransparentPixels);
  const auto [image_all, image_mixed] = lock_state_for_flag(kLayerLockImagePixels);
  const auto [position_all, position_mixed] = lock_state_for_flag(kLayerLockPosition);
  bool any_lock = false;
  bool all_lock = !ids_for_lock_controls.empty();
  for (const auto id : ids_for_lock_controls) {
    const auto* selected_layer = document().find_layer(id);
    const auto flags = selected_layer != nullptr ? layer_lock_flags(*selected_layer) : kLayerLockNone;
    any_lock = any_lock || (flags & kLayerLockAll) != kLayerLockNone;
    all_lock = all_lock && (flags & kLayerLockAll) == kLayerLockAll;
  }
  set_layer_lock_control_state(lock_transparent_pixels_button_, transparent_all, transparent_mixed,
                               tr("Lock transparent pixels"));
  set_layer_lock_control_state(lock_image_pixels_button_, image_all, image_mixed, tr("Lock image pixels"));
  set_layer_lock_control_state(lock_position_button_, position_all, position_mixed, tr("Lock position"));
  set_layer_lock_control_state(lock_all_button_, all_lock, any_lock && !all_lock, tr("Lock all"));
  if (layer_prevent_auto_nesting_action_ != nullptr) {
    layer_prevent_auto_nesting_action_->setChecked(lock_state_for_flag(kLayerLockArtboardAutonest).first);
  }
  if (layer_lock_transparent_pixels_action_ != nullptr) {
    layer_lock_transparent_pixels_action_->setChecked(transparent_all);
  }
  const auto edit_allowed = !preview_dialog_edit_locked();
  if (layer_blending_options_action_ != nullptr) {
    layer_blending_options_action_->setEnabled(edit_allowed);
  }
  if (layer_style_presets_action_ != nullptr) {
    layer_style_presets_action_->setEnabled(edit_allowed);
  }
  refresh_layer_style_action_states();
  refresh_combine_shapes_action_states();
  refresh_layer_alignment_action_states();
  const auto active_pixels_locked = layer_id_locks_image_pixels(layer->id());
  // The rasterize actions act on the whole selection, folders expanded to
  // their contents, so their enabled state weighs the same set of layers.
  const auto rasterize_ids = rasterize_target_layer_ids(ids_for_lock_controls);
  const auto can_rasterize_any = [this, &rasterize_ids](const auto& allows) {
    return std::any_of(rasterize_ids.begin(), rasterize_ids.end(), [this, &allows](LayerId id) {
      const auto* candidate = std::as_const(document()).find_layer(id);
      return candidate != nullptr && !layer_id_locks_image_pixels(id) && allows(*candidate);
    });
  };
  if (layer_rasterize_action_ != nullptr) {
    layer_rasterize_action_->setEnabled(
        edit_allowed && can_rasterize_any([](const Layer& candidate) { return layer_can_rasterize(candidate); }));
  }
  if (layer_rasterize_layer_style_action_ != nullptr) {
    layer_rasterize_layer_style_action_->setEnabled(
        edit_allowed &&
        can_rasterize_any([](const Layer& candidate) { return layer_can_rasterize_layer_style(candidate); }));
  }
  // The mask commands act on every selected layer they apply to (local-029); the checkable
  // entries show the active layer's mask, or the first selected one's when it has none.
  const auto mask_state = layer_mask_command_state();
  const auto* toggle_layer = mask_state.toggle_layer != nullptr ? mask_state.toggle_layer : layer;
  if (delete_layer_mask_action_ != nullptr) {
    delete_layer_mask_action_->setEnabled(edit_allowed && mask_state.any_mask);
  }
  if (link_layer_mask_action_ != nullptr) {
    link_layer_mask_action_->setEnabled(edit_allowed && mask_state.any_mask);
    link_layer_mask_action_->setChecked(layer_mask_linked(*toggle_layer));
  }
  if (disable_layer_mask_action_ != nullptr) {
    const auto* smart_filters = std::as_const(*layer).smart_filter_stack();
    const auto has_editable_smart_mask =
        smart_filters != nullptr &&
        smart_filters->support == SmartFilterStackSupport::Supported &&
        !smart_filters->mask.pixels.empty() &&
        smart_filter_mask_document_editing_supported(
            document().width(), document().height());
    const auto editing_smart_mask =
        canvas_ != nullptr && canvas_->editing_smart_filter_mask() &&
        canvas_->smart_filter_mask_owner_id() == layer->id();
    disable_layer_mask_action_->setEnabled(
        edit_allowed && (mask_state.any_mask || (!active_pixels_locked && has_editable_smart_mask)));
    disable_layer_mask_action_->setChecked(
        editing_smart_mask ? !smart_filters->mask.enabled
                           : toggle_layer->mask().has_value() &&
                                 toggle_layer->mask()->disabled);
  }
  if (invert_layer_mask_action_ != nullptr) {
    const auto* smart_filters = std::as_const(*layer).smart_filter_stack();
    const auto has_editable_smart_mask =
        smart_filters != nullptr &&
        smart_filters->support == SmartFilterStackSupport::Supported &&
        !smart_filters->mask.pixels.empty() &&
        smart_filter_mask_document_editing_supported(
            document().width(), document().height());
    invert_layer_mask_action_->setEnabled(
        edit_allowed && (mask_state.any_mask || (!active_pixels_locked && has_editable_smart_mask)));
  }
  if (apply_layer_mask_action_ != nullptr) {
    apply_layer_mask_action_->setEnabled(edit_allowed && mask_state.any_apply);
  }
  refresh_layer_clipping_action_state();
  if (canvas_ != nullptr && canvas_->layer_edit_target() == CanvasWidget::LayerEditTarget::Mask &&
      !layer->mask().has_value()) {
    // The mask is gone (deleted, applied, or undone away) - fall back to editing pixels.
    canvas_->set_layer_edit_target(CanvasWidget::LayerEditTarget::Content);
    update_layer_target_styles(layer_list_, active, CanvasWidget::LayerEditTarget::Content);
  }
  if (canvas_ != nullptr && canvas_->layer_edit_target() == CanvasWidget::LayerEditTarget::Mask &&
      !layer->mask().has_value() &&
      canvas_->mask_display_mode() != CanvasWidget::MaskDisplayMode::None) {
    canvas_->set_mask_display_mode(CanvasWidget::MaskDisplayMode::None);
  }
  if (canvas_ != nullptr && canvas_->editing_smart_filter_mask()) {
    const auto owner = canvas_->smart_filter_mask_owner_id();
    const auto* owner_layer = owner.has_value()
                                  ? std::as_const(document()).find_layer(*owner)
                                  : nullptr;
    const auto* owner_stack = owner_layer != nullptr
                                  ? owner_layer->smart_filter_stack()
                                  : nullptr;
    auto pixels = owner_stack != nullptr &&
                          owner_stack->support ==
                              SmartFilterStackSupport::Supported
                      ? materialize_smart_filter_mask(
                            owner_stack->mask, document().width(),
                            document().height())
                      : std::nullopt;
    if (!owner.has_value() || !pixels.has_value() ||
        active != owner) {
      canvas_->clear_smart_filter_mask_edit_target();
      update_layer_target_styles(layer_list_, active,
                                 CanvasWidget::LayerEditTarget::Content);
    } else {
      static_cast<void>(canvas_->resync_smart_filter_mask_edit_target(
          *owner, std::move(*pixels)));
    }
  }
  const auto editing_layer_mask =
      canvas_ != nullptr && layer->mask().has_value() &&
      canvas_->layer_edit_target() == CanvasWidget::LayerEditTarget::Mask;
  const auto* smart_filters = std::as_const(*layer).smart_filter_stack();
  const auto has_editable_smart_mask =
      smart_filters != nullptr &&
      smart_filters->support == SmartFilterStackSupport::Supported &&
      !smart_filters->mask.pixels.empty() &&
      smart_filter_mask_document_editing_supported(
          document().width(), document().height());
  const auto editing_smart_mask =
      canvas_ != nullptr && canvas_->editing_smart_filter_mask() &&
      canvas_->smart_filter_mask_owner_id() == layer->id();
  const auto editing_mask = editing_layer_mask || editing_smart_mask;
  if (edit_layer_mask_action_ != nullptr) {
    edit_layer_mask_action_->setEnabled(
        edit_allowed && (layer->mask().has_value() || has_editable_smart_mask));
    edit_layer_mask_action_->setChecked(editing_mask);
  }
  if (mask_overlay_action_ != nullptr) {
    mask_overlay_action_->setEnabled(layer->mask().has_value() ||
                                     has_editable_smart_mask);
    mask_overlay_action_->setChecked(canvas_ != nullptr && editing_mask &&
                                     canvas_->mask_display_mode() == CanvasWidget::MaskDisplayMode::Overlay);
  }
  if (view_layer_mask_action_ != nullptr) {
    view_layer_mask_action_->setEnabled(layer->mask().has_value() ||
                                        has_editable_smart_mask);
    view_layer_mask_action_->setChecked(canvas_ != nullptr && editing_mask &&
                                        canvas_->mask_display_mode() == CanvasWidget::MaskDisplayMode::Grayscale);
  }
  if (canvas_ != nullptr) {
    update_layer_target_styles(layer_list_, active, canvas_->layer_edit_target());
  }
  refresh_edit_target_chip();
  if (vector_appearance_controls_live()) {
    // Undo/redo and dialog edits land here: keep the options-bar appearance
    // mirrors following the active shape layer (the Photoshop sticky sync).
    sync_shape_appearance_options_from_active_layer();
  }
  updating_layer_controls_ = false;
  refresh_document_info();
}

void MainWindow::refresh_status_selection_info() {
  if (status_selection_info_label_ == nullptr) {
    return;
  }
  // The canvas reads the selection region's stored extents (or the live gesture's
  // points), never the selection mask, so this is cheap on every mouse move.
  const auto bounds = has_active_document() && canvas_ != nullptr ? canvas_->selection_readout_rect()
                                                                  : std::optional<QRect>{};
  if (!bounds.has_value()) {
    status_selection_info_label_->set_readout({});
    return;
  }
  const auto& active = std::as_const(document());
  const auto& print = active.print_settings();
  status_selection_info_label_->set_readout(StatusSelectionInfoLabel::describe(
      *bounds, ruler_unit_, QSize(active.width(), active.height()), print.horizontal_ppi, print.vertical_ppi));
}

void MainWindow::refresh_status_document_info() {
  refresh_status_selection_info();
  if (status_document_info_label_ == nullptr) {
    return;
  }
  if (!has_active_document()) {
    status_document_info_label_->set_info({});
    return;
  }
  // None of this reads pixels: memory comes from buffer byte counts, the profile
  // name from the kept ICC header and tags.
  StatusDocumentInfoLabel::ColorContext color;
  if (session().cmyk_proof) {
    color.cmyk_proof = true;
    color.cmyk_profile_name = QString::fromStdString(working_cmyk_space()->profile_description());
  }
  // The field may reach a third of the way across the bar. It follows the Fit button
  // and its separator, whose places are known even while the field is still hidden.
  auto field_left = 0;
  if (const auto* fit = zoom_status_controls_->findChild<QWidget*>(QStringLiteral("statusZoomFitButton"),
                                                                   Qt::FindDirectChildrenOnly);
      fit != nullptr) {
    const auto spacing = zoom_status_controls_->layout()->spacing();
    field_left = zoom_status_controls_->x() + fit->geometry().right() + 1 + spacing;
    if (const auto* line = zoom_status_controls_->findChild<QWidget*>(QStringLiteral("statusInfoSeparator"),
                                                                      Qt::FindDirectChildrenOnly);
        line != nullptr) {
      field_left += line->width() + spacing;
    }
  }
  status_document_info_label_->set_width_budget(std::max(1, zoom_status_bar_->width() / 3 - field_left));
  status_document_info_label_->set_info(StatusDocumentInfoLabel::describe(std::as_const(document()), color));
}

void MainWindow::refresh_properties_document_path() {
  if (document_path_label_ == nullptr) {
    return;
  }
  if (!has_active_document()) {
    document_path_label_->set_path(QString(), QString(), QString());
    document_path_label_->hide();
    return;
  }
  const auto& active_session = session();
  document_path_label_->set_path(tr("File: %1"), session_file_path_text(active_session),
                                 session_no_file_text(active_session));
  document_path_label_->show();
}

void MainWindow::refresh_document_info() {
  const UiProfileScope profile_scope("refresh_document_info");
  refresh_ruler_unit_field_metrics();  // the PPI is per document
  refresh_ruler_readout();  // the ruler unit, the PPI and the line are per document
  sync_vector_shape_size_spins();
  sync_layer_size_fields();
  sync_artboard_controls();
  refresh_palette_panel();
  schedule_palette_compliance_check();
  if (zoom_status_edit_ != nullptr) {
    const bool has_view = has_active_document() && canvas_ != nullptr;
    if (zoom_status_controls_ != nullptr) {
      zoom_status_controls_->setEnabled(has_view);
    }
    zoom_status_edit_->setEnabled(has_view);
    if (has_view) {
      zoom_status_edit_->set_display_zoom(canvas_->view_zoom());
    } else {
      zoom_status_edit_->clear_display();
    }
  }
  refresh_status_document_info();
  refresh_properties_document_path();
  if (document_info_label_ == nullptr) {
    return;
  }
  // The shape section's button follows the active layer on every refresh, deselection and
  // closed documents included (GitHub issue 273).
  const auto hide_shape_section = [this] {
    if (properties_edit_appearance_button_ != nullptr) {
      properties_edit_appearance_button_->setVisible(false);
    }
  };

  if (!has_active_document()) {
    hide_shape_section();
    set_property_label_text(document_info_label_, tr("No document"));
    set_property_label_text(active_layer_info_label_, tr("Layer: No active layer"));
    for (auto* label : {active_layer_geometry_label_, active_layer_mask_label_, active_layer_adjustment_label_,
                        active_layer_text_label_, active_layer_shape_label_, active_tool_info_label_}) {
      set_property_label_text(label, QString());
    }
    if (canvas_info_label_ != nullptr) {
      canvas_info_label_->setText(tr("X: -\nY: -\nRGB: -\nRect: -"));
    }
    return;
  }

  const auto& doc = document();
  const auto& active_session = session();
  const auto zoom_percent = canvas_ == nullptr ? 100 : static_cast<int>(std::round(canvas_->view_zoom() * 100.0));
  // Physical size in the ruler unit (inches while the rulers are pixel/percent),
  // per-axis PPI so anisotropic documents report their true print size.
  const auto info_unit = measurement_unit_is_physical(ruler_unit_) ? ruler_unit_ : MeasurementUnit::Inches;
  const auto physical_width =
      pixels_to_measurement_unit(doc.width(), info_unit, doc.print_settings().horizontal_ppi, doc.width());
  const auto physical_height =
      pixels_to_measurement_unit(doc.height(), info_unit, doc.print_settings().vertical_ppi, doc.height());
  set_property_label_text(document_info_label_,
                          tr("Document: %1 x %2 px | %3 x %4 %5 | %6 ppi | %7 | %8 layers | Zoom %9% | %10")
                              .arg(doc.width())
                              .arg(doc.height())
                              .arg(physical_width, 0, 'f', 2)
                              .arg(physical_height, 0, 'f', 2)
                              .arg(measurement_unit_suffix(info_unit))
                              .arg(static_cast<int>(std::round(doc.print_settings().horizontal_ppi)))
                              .arg(pixel_format_name(doc.format()))
                              .arg(layer_tree_count(doc.layers()))
                              .arg(zoom_percent)
                              .arg(session_is_modified(active_session) ? tr("Unsaved changes") : tr("Saved")));

  const auto active = doc.active_layer_id();
  const auto* layer = active.has_value() ? doc.find_layer(*active) : nullptr;
  if (layer == nullptr) {
    hide_shape_section();
    set_property_label_text(active_layer_info_label_, tr("Layer: No active layer"));
    for (auto* label : {active_layer_geometry_label_, active_layer_mask_label_, active_layer_adjustment_label_,
                        active_layer_text_label_, active_layer_shape_label_}) {
      set_property_label_text(label, QString());
    }
  } else {
    const auto effective_lock_flags = layer_id_effective_lock_flags(layer->id());
    QStringList lock_parts;
    if ((effective_lock_flags & kLayerLockTransparentPixels) != kLayerLockNone) {
      lock_parts << tr("transparent");
    }
    if ((effective_lock_flags & kLayerLockImagePixels) != kLayerLockNone) {
      lock_parts << tr("image pixels");
    }
    if ((effective_lock_flags & kLayerLockPosition) != kLayerLockNone) {
      lock_parts << tr("position");
    }
    const auto lock_state = lock_parts.isEmpty() ? QString() : tr(" | Locks: %1").arg(lock_parts.join(QStringLiteral(", ")));
    const auto opacity = OpacityValue::from_unit(layer->opacity());
    set_property_label_text(active_layer_info_label_,
                            (opacity.is_exact() ? tr("Layer: %1 | %2 | Mode: %3 | Opacity: %4 | %5%6")
                                                : tr("Layer: %1 | %2 | Mode: %3 | Opacity: %4% | %5%6"))
                                .arg(QString::fromStdString(layer->name()))
                                .arg(layer_is_artboard(*layer)       ? QObject::tr("Artboard")
                                     : layer_is_smart_object(*layer) ? layer_kind_name(LayerKind::SmartObject)
                                     : layer_is_text(*layer)         ? layer_kind_name(LayerKind::Text)
                                     : layer_is_vector_shape(*layer) ? layer_kind_name(LayerKind::Vector)
                                                                     : layer_kind_name(layer->kind()))
                                .arg(blend_mode_name(layer->blend_mode()))
                                .arg(opacity.is_exact() ? opacity_text(opacity) : QString::number(opacity.percent()))
                                .arg(layer->visible() ? tr("Visible") : tr("Hidden"))
                                .arg(lock_state));
    QString geometry = tr("Geometry: Bounds: %1").arg(rect_summary(properties_layer_bounds(*layer)));
    if (layer->kind() == LayerKind::Pixel || layer->kind() == LayerKind::Text) {
      geometry += tr(" | Pixels: %1").arg(pixel_format_name(layer->pixels().format()));
    } else if (layer->kind() == LayerKind::Group) {
      geometry += tr(" | Contents: %1 layers").arg(layer_descendant_count(*layer));
    }
    geometry += tr(" | Effects: %1").arg(layer_style_summary(layer->layer_style()));
    set_property_label_text(active_layer_geometry_label_, geometry);
    if (!layer->mask().has_value()) {
      set_property_label_text(active_layer_mask_label_, QString());
    } else {
      const auto& mask = *layer->mask();
      const auto target = canvas_ != nullptr && canvas_->layer_edit_target() == CanvasWidget::LayerEditTarget::Mask
                              ? tr("Target: Mask")
                              : tr("Target: Pixels");
      set_property_label_text(active_layer_mask_label_,
                              tr("Mask: %1 | %2 | %3 | Bounds %4 | Default %5")
                                  .arg(mask.disabled ? tr("Disabled") : tr("Enabled"))
                                  .arg(layer_mask_linked(*layer) ? tr("Linked") : tr("Unlinked"))
                                  .arg(target)
                                  .arg(rect_summary(mask.bounds))
                                  .arg(mask.default_color));
    }
    if (layer->kind() == LayerKind::Adjustment) {
      set_property_label_text(active_layer_adjustment_label_,
                              tr("Adjustment: %1").arg(adjustment_settings_summary(*layer)));
    } else {
      set_property_label_text(active_layer_adjustment_label_, QString());
    }
    if (layer_is_text(*layer)) {
      set_property_label_text(active_layer_text_label_, tr("Text: %1").arg(text_layer_summary(*layer, doc)));
    } else {
      set_property_label_text(active_layer_text_label_, QString());
    }
    const auto* shape = layer_is_vector_shape(*layer) ? std::as_const(*layer).vector_shape() : nullptr;
    if (shape != nullptr) {
      const auto paint_name = [](const VectorFill& paint) {
        switch (paint.kind) {
          case VectorFillKind::None:
            return tr("none");
          case VectorFillKind::Gradient:
            return tr("gradient");
          case VectorFillKind::Pattern:
            return tr("pattern");
          case VectorFillKind::Solid:
            break;
        }
        return QColor(paint.color.red, paint.color.green, paint.color.blue).name(QColor::HexRgb);
      };
      const auto stroke = shape->stroke.enabled
                              ? tr("%1 px %2").arg(shape->stroke.width, 0, 'f', 1).arg(paint_name(shape->stroke.content))
                              : tr("off");
      if (layer_is_fill_layer(*layer)) {
        set_property_label_text(active_layer_shape_label_, tr("Fill layer: %1").arg(paint_name(shape->fill)));
      } else {
        set_property_label_text(active_layer_shape_label_,
                                tr("Shape: Fill %1 | Stroke %2 | Feather %3 px | Density %4%")
                                    .arg(paint_name(shape->fill))
                                    .arg(stroke)
                                    .arg(shape->feather, 0, 'f', 1)
                                    .arg(static_cast<int>(std::lround(shape->density * 100.0 / 255.0))));
      }
    } else {
      set_property_label_text(active_layer_shape_label_, QString());
    }
    if (properties_edit_appearance_button_ != nullptr) {
      properties_edit_appearance_button_->setVisible(shape != nullptr && vector_lock_reason(*layer).empty());
    }
  }

  if (active_tool_info_label_ != nullptr && canvas_ != nullptr) {
    QStringList lines;
    lines << tr("Tool: %1").arg(tool_name(current_tool_));
    if (current_tool_ == CanvasTool::Brush || current_tool_ == CanvasTool::MixerBrush ||
        current_tool_ == CanvasTool::PatternStamp ||
        current_tool_ == CanvasTool::Clone ||
        current_tool_ == CanvasTool::Healing ||
        current_tool_ == CanvasTool::Smudge || current_tool_ == CanvasTool::Eraser ||
        current_tool_ == CanvasTool::Line || current_tool_ == CanvasTool::Rectangle ||
        current_tool_ == CanvasTool::Ellipse) {
      lines << tr("Size: %1 px").arg(canvas_->brush_size());
      if (current_tool_ == CanvasTool::MixerBrush) {
        lines << tr("Wet: %1% | Load: %2% | Mix: %3% | Flow: %4%")
                     .arg(canvas_->mixer_wet())
                     .arg(canvas_->mixer_load())
                     .arg(canvas_->mixer_mix())
                     .arg(canvas_->mixer_flow());
        if (canvas_->mixer_sample_all_layers()) {
          lines << tr("Sample All Layers");
        }
      } else if (current_tool_ == CanvasTool::Smudge) {
        lines << tr("Strength: %1%").arg(canvas_->smudge_strength());  // GitHub issue 675
      } else {
        const auto opacity = canvas_->brush_opacity_value();
        lines << (opacity.is_exact() ? tr("Opacity: %1").arg(opacity_text(opacity))
                                     : tr("Opacity: %1%").arg(opacity.percent()));
      }
      lines << tr("Softness: %1%").arg(canvas_->brush_softness());
      if ((current_tool_ == CanvasTool::Brush || current_tool_ == CanvasTool::MixerBrush ||
           current_tool_ == CanvasTool::Eraser) &&
          canvas_->brush_smoothing() > 0) {
        lines << tr("Smoothing: %1%").arg(canvas_->brush_smoothing());
      }
      if (current_tool_ == CanvasTool::Brush || current_tool_ == CanvasTool::PatternStamp) {
        lines << tr("Flow: %1%").arg(canvas_->brush_flow());
        if (current_tool_ == CanvasTool::Brush) {
          lines << (canvas_->brush_build_up() ? tr("Airbrush: on") : tr("Airbrush: off"));
        }
      }
      if (current_tool_ == CanvasTool::Clone || current_tool_ == CanvasTool::Healing) {
        lines << retouch_sample_info_text();
      }
    } else if (current_tool_ == CanvasTool::SpotHealing) {
      lines << tr("Size: %1 px").arg(canvas_->brush_size())
            << tr("Softness: %1%").arg(canvas_->brush_softness())
            << retouch_sample_info_text();
    } else if (current_tool_ == CanvasTool::PatchTool) {
      lines << (canvas_->patch_tool_mode() == CanvasWidget::PatchToolMode::Destination ? tr("Destination")
                                                                                       : tr("Source"))
            << retouch_sample_info_text();
      if (canvas_->patch_tool_transparent()) {
        lines << tr("Transparent");
      }
    } else if (current_tool_ == CanvasTool::ContentAwareMove) {
      lines << (canvas_->content_aware_move_mode() == CanvasWidget::ContentAwareMoveMode::Extend ? tr("Extend")
                                                                                              : tr("Move"))
            << (canvas_->content_aware_move_destination() == CanvasWidget::ContentAwareMoveDestination::NewLayer
                    ? tr("New Layer")
                    : tr("Current Layer"))
            << retouch_sample_info_text();
      if (canvas_->content_aware_move_object_selection() && patchy::ai::segmentation_available()) {
        lines << tr("Object Selection");
      }
      lines << tr("Selection: feather %1 px, %2")
                   .arg(current_selection_feather_radius_)
                   .arg(current_selection_antialias_ ? tr("anti-aliased") : tr("hard edge"));
    } else if (current_tool_ == CanvasTool::PerspectiveCrop) {
      if (const auto quad = canvas_->perspective_crop_quad(); quad.has_value()) {
        const std::array<double, 8> corners{(*quad)[0].x(), (*quad)[0].y(), (*quad)[1].x(), (*quad)[1].y(),
                                            (*quad)[2].x(), (*quad)[2].y(), (*quad)[3].x(), (*quad)[3].y()};
        const auto size = patchy::perspective_crop_auto_size(corners);
        lines << tr("Corners: %1 x %2 px apart").arg(size[0]).arg(size[1]);
      } else {
        lines << tr("Corners: none placed");
      }
    } else if (current_tool_ == CanvasTool::Crop) {
      if (canvas_->crop_ratio_width() > 0.0 && canvas_->crop_ratio_height() > 0.0) {
        lines << tr("Ratio: %1 : %2").arg(canvas_->crop_ratio_width()).arg(canvas_->crop_ratio_height());
      } else {
        lines << tr("Ratio: unconstrained");
      }
      if (const auto crop_rect = canvas_->crop_session_rect(); crop_rect.has_value()) {
        lines << tr("Crop: %1 x %2 px").arg(crop_rect->width()).arg(crop_rect->height());
        if (canvas_->crop_session_angle() != 0.0) {
          lines << tr("Angle: %1°").arg(canvas_->crop_session_angle(), 0, 'f', 1);
        }
      }
    } else if (current_tool_ == CanvasTool::ColorReplace || current_tool_ == CanvasTool::BackgroundEraser) {
      lines << tr("Size: %1 px").arg(canvas_->brush_size()) << tr("Softness: %1%").arg(canvas_->brush_softness());
    } else if (current_tool_ == CanvasTool::Dodge || current_tool_ == CanvasTool::Burn ||
               current_tool_ == CanvasTool::Sponge || current_tool_ == CanvasTool::BlurBrush ||
               current_tool_ == CanvasTool::SharpenBrush) {
      lines << tr("Size: %1 px").arg(canvas_->brush_size())
            << tr("Strength: %1%").arg(canvas_->local_adjustment_strength())
            << tr("Softness: %1%").arg(canvas_->brush_softness());
    } else if (current_tool_ == CanvasTool::MagicWand) {
      lines << tr("Tolerance: %1 | %2 | %3")
                   .arg(canvas_->wand_tolerance())
                   .arg(canvas_->wand_contiguous() ? tr("contiguous") : tr("non-contiguous"))
                   .arg(canvas_->wand_sample_all_layers() ? tr("sample all layers") : tr("active layer"));
    } else if (current_tool_ == CanvasTool::QuickSelect) {
      lines << tr("Size: %1 px | %2 | %3")
                   .arg(canvas_->quick_select_size())
                   .arg(canvas_->quick_select_sample_all_layers() ? tr("sample all layers") : tr("active layer"))
                   .arg(canvas_->quick_select_enhance_edge() ? tr("enhance edge") : tr("raw edge"));
    } else if (current_tool_ == CanvasTool::SelectionBrush) {
      lines << tr("Size: %1 px").arg(canvas_->selection_brush_size())
            << tr("Hardness: %1%").arg(canvas_->selection_brush_hardness())
            << tr("Opacity: %1%").arg(canvas_->selection_brush_opacity());
    } else if (current_tool_ == CanvasTool::ObjectSelect) {
      lines << (canvas_->object_select_sample_all_layers() ? tr("Object Selection: sample all layers")
                                                           : tr("Object Selection: active layer"));
      lines << tr("Selection: feather %1 px, %2")
                   .arg(current_selection_feather_radius_)
                   .arg(current_selection_antialias_ ? tr("anti-aliased") : tr("hard edge"));
    } else if (current_tool_ == CanvasTool::MagneticLasso) {
      lines << tr("Width: %1 px | Contrast: %2% | Frequency: %3")
                   .arg(canvas_->magnetic_lasso_width())
                   .arg(canvas_->magnetic_lasso_edge_contrast())
                   .arg(canvas_->magnetic_lasso_frequency());
      lines << tr("Selection: feather %1 px, %2")
                   .arg(current_selection_feather_radius_)
                   .arg(current_selection_antialias_ ? tr("anti-aliased") : tr("hard edge"));
    } else if (current_tool_ == CanvasTool::Marquee || current_tool_ == CanvasTool::EllipticalMarquee ||
               current_tool_ == CanvasTool::Lasso || current_tool_ == CanvasTool::PolygonLasso) {
      lines << tr("Selection: feather %1 px, %2")
                   .arg(current_selection_feather_radius_)
                   .arg(current_selection_antialias_ ? tr("anti-aliased") : tr("hard edge"));
    } else if (is_type_tool(current_tool_) && text_size_spin_ != nullptr) {
      lines << tr("Text size: %1 pt").arg(format_text_points(text_size_spin_->value()));
    }
    set_property_label_text(active_tool_info_label_, lines.join(QStringLiteral(" | ")));
  }
}

void MainWindow::update_canvas_info(CanvasInfoState info) {
  refresh_status_selection_info();
  if (canvas_info_label_ == nullptr) {
    return;
  }

  auto x_value = QStringLiteral("-");
  auto y_value = QStringLiteral("-");
  QString color_line = tr("RGB: -");
  if (info.inside_document) {
    x_value = QString::number(info.document_point.x());
    y_value = QString::number(info.document_point.y());
    const auto color = info.color;
    color_line = tr("RGB: %1, %2, %3  #%4%5%6")
                     .arg(color.red())
                     .arg(color.green())
                     .arg(color.blue())
                     .arg(color.red(), 2, 16, QLatin1Char('0'))
                     .arg(color.green(), 2, 16, QLatin1Char('0'))
                     .arg(color.blue(), 2, 16, QLatin1Char('0'))
                     .toUpper();
    // The same pixel in the working CMYK space (docs/cmyk.md).
    const auto ink = working_cmyk_space()->cmyk_from_rgb({static_cast<std::uint8_t>(color.red()),
                                                          static_cast<std::uint8_t>(color.green()),
                                                          static_cast<std::uint8_t>(color.blue())});
    color_line += QLatin1Char('\n') + alpha_readout_text(info.alpha);
    color_line += QLatin1Char('\n') + tr("CMYK: %1, %2, %3, %4")
                                          .arg(format_percent(ink.cyan, 0), format_percent(ink.magenta, 0),
                                               format_percent(ink.yellow, 0), format_percent(ink.black, 0));
    if (has_active_document() && color.alpha() > 0) {
      const auto name = palette_color_name(std::as_const(document()),
          {static_cast<std::uint8_t>(color.red()), static_cast<std::uint8_t>(color.green()), static_cast<std::uint8_t>(color.blue())});
      if (!name.empty()) { color_line = QString::fromUtf8(name.data(), static_cast<qsizetype>(name.size())) + QLatin1Char('\n') + color_line; }
    }
    if (info.linear_color.has_value()) {
      // 32-bit documents (docs/high-bit-depth.md): the linear values, as Photoshop's
      // Info panel shows them.
      color_line += QLatin1Char('\n') + tr("Linear RGB: %1, %2, %3")
                                            .arg((*info.linear_color)[0], 0, 'f', 4)
                                            .arg((*info.linear_color)[1], 0, 'f', 4)
                                            .arg((*info.linear_color)[2], 0, 'f', 4);
    }
  }

  QString rect_line = tr("Rect: -");
  if (info.active_rect.has_value() && !info.active_rect->isEmpty()) {
    const auto rect = info.active_rect->normalized();
    rect_line = tr("%1: %2 x %3  at %4, %5")
                    .arg(info.active_rect_label.isEmpty() ? tr("Rect") : info.active_rect_label)
                    .arg(rect.width())
                    .arg(rect.height())
                    .arg(rect.x())
                    .arg(rect.y());
  }

  canvas_info_label_->setTextFormat(Qt::PlainText);
  canvas_info_label_->setText(
      tr("X: %1\nY: %2\n%3\n%4").arg(x_value).arg(y_value).arg(color_line).arg(rect_line));
}

}  // namespace patchy::ui
