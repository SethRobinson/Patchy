#include "ui/animation_preview_window.hpp"

#include "formats/gif_document_io.hpp"
#include "formats/animation_frames.hpp"
#include "formats/animation_timing.hpp"
#include "ui/action_icons.hpp"
#include "ui/image_save_options_dialog.hpp"
#include "ui/app_settings.hpp"
#include "ui/dialog_utils.hpp"
#include "ui/icon_theme.hpp"
#include "ui/localization.hpp"
#include "ui/theme_palette.hpp"
#include "ui/theme_qss.hpp"

#include <QAbstractButton>
#include <QAction>
#include <QCheckBox>
#include <QDoubleSpinBox>
#include <QDialog>
#include <QEvent>
#include <QFrame>
#include <QFontMetrics>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QLocale>
#include <QMenu>
#include <QPainter>
#include <QPointer>
#include <QResizeEvent>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QStyle>
#include <QStyleOptionGroupBox>
#include <QToolButton>
#include <QValidator>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>

namespace patchy::ui {

namespace {

// Frames declaring a 0 delay would rearm the timer instantly; the preview floors them
// near a video rate instead (GIF viewers apply similar minimums).
constexpr int kMinimumFrameDelayMs = 10;

constexpr std::array<int, 5> kFrameDelayPresetsMs{50, 100, 200, 500, 1000};

// The - and + buttons step a delay field by a tenth of a second.
constexpr double kFrameDelayStepSeconds = 0.1;

// A delay field's text: a number of seconds (the locale's decimal point, at most three
// decimals, 0 to kMaxFrameDelayMs), optionally followed by the unit suffix. nullopt for
// anything else, empty text included.
std::optional<int> parse_delay_field_text(QString text, const QString& suffix, const QLocale& locale) {
  // A right-to-left unit is displayed inside a direction isolate, which a typed unit does
  // not have: both sides are compared bare.
  text = without_direction_isolates(std::move(text)).trimmed();
  const auto unit = without_direction_isolates(suffix).trimmed();
  if (!unit.isEmpty() && text.endsWith(unit, Qt::CaseInsensitive)) {
    text.chop(unit.size());
    text = text.trimmed();
  }
  if (text.isEmpty()) return std::nullopt;
  bool ok = false;
  double seconds = locale.toDouble(text, &ok);
  if (!ok) seconds = QLocale::c().toDouble(text, &ok);
  if (!ok || !std::isfinite(seconds) || seconds < 0.0) return std::nullopt;
  const auto delay_ms = std::llround(seconds * 1000.0);
  if (delay_ms > animation::kMaxFrameDelayMs) return std::nullopt;
  return static_cast<int>(delay_ms);
}

// Seconds with at most three decimals and no trailing zeros ("0.1", "0.125", "2"), and no
// group separator, so the text always parses back.
QString format_delay_seconds(double seconds, QLocale locale) {
  locale.setNumberOptions(locale.numberOptions() | QLocale::OmitGroupSeparator);
  auto text = locale.toString(seconds, 'f', 3);
  const auto point = locale.decimalPoint();
  if (text.contains(point)) {
    while (text.endsWith(QLatin1Char('0'))) text.chop(1);
    if (text.endsWith(point)) text.chop(point.size());
  }
  return text;
}

// One delay field (GitHub issue 198 follow-up): type seconds, with or without the unit, or
// step with the - and + buttons of the shared dialog spin style. Text it cannot use (letters,
// nothing, past the maximum) puts the last value back when the edit is committed.
class DelaySecondsSpinBox final : public QDoubleSpinBox {
public:
  DelaySecondsSpinBox(const QString& suffix, QWidget* parent) : QDoubleSpinBox(parent) {
    setDecimals(3);
    setRange(0.0, animation::kMaxFrameDelayMs / 1000.0);
    setSingleStep(kFrameDelayStepSeconds);
    setSuffix(suffix);
    // valueChanged only on Return, focus leaving, a step or a preset, never per keystroke.
    setKeyboardTracking(false);
    setCorrectionMode(QAbstractSpinBox::CorrectToPreviousValue);
    setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    // The field stretches so its drop-down ends at the right edge of the buttons below it.
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  }

  // At least as wide as a long delay ("9999.19 s") plus the shared spin style's padding (6 px
  // left, 54 px for the - and + buttons), its border and a little air. Measured when the
  // layout asks, so the font is the polished one.
  QSize sizeHint() const override {
    auto size = QDoubleSpinBox::sizeHint();
    const auto sample = format_delay_seconds(9999.19, locale()) + suffix();
    size.setWidth(fontMetrics().horizontalAdvance(sample) + 6 + 54 + 2 + 6);
    return size;
  }
  QSize minimumSizeHint() const override { return sizeHint(); }

  QString textFromValue(double value) const override { return format_delay_seconds(value, locale()); }

  double valueFromText(const QString& text) const override {
    return parse_delay_field_text(text, suffix(), locale())
               .value_or(static_cast<int>(std::llround(value() * 1000.0))) /
           1000.0;
  }

  QValidator::State validate(QString& input, int& pos) const override {
    // Qt's spin validator keeps the suffix on the end of the text, so a unit typed by hand
    // lands in front of it ("0.125 s s"): the typed one replaces the kept one.
    // The typed unit has no direction isolate, so it is compared with the bare suffix.
    const auto unit = without_direction_isolates(suffix()).trimmed();
    if (!unit.isEmpty() && input.endsWith(suffix())) {
      const auto head = input.left(input.size() - suffix().size());
      if (without_direction_isolates(head).trimmed().endsWith(unit, Qt::CaseInsensitive)) {
        input = head;
        pos = std::min(pos, static_cast<int>(input.size()));
      }
    }
    if (parse_delay_field_text(input, suffix(), locale()).has_value()) return QValidator::Acceptable;
    // Partial entries ("", "0.", "1 ") stay editable; symbols do not.
    for (const QChar c : input) {
      if (!c.isDigit() && !c.isSpace() && !c.isLetter() && c != QLatin1Char('.') && c != QLatin1Char(',')) {
        return QValidator::Invalid;
      }
    }
    return QValidator::Intermediate;
  }
};

// The presets drop-down that sits against a delay field's right edge (the interface-scale
// field's pattern in Preferences): picking one sets the field, and the preset the field
// holds is ticked when the list opens.
QToolButton* add_delay_presets_button(QDoubleSpinBox* field, const QString& object_name, const QString& tooltip,
                                      QWidget* parent) {
  auto* button = new QToolButton(parent);
  button->setObjectName(object_name);
  button->setPopupMode(QToolButton::InstantPopup);
  button->setToolButtonStyle(Qt::ToolButtonIconOnly);
  button->setIcon(themed_svg_icon(QStringLiteral("chevron-down")));
  button->setToolTip(tooltip);
  button->setAccessibleName(tooltip);
  auto* menu = new QMenu(button);
  menu->setObjectName(object_name + QStringLiteral("Menu"));
  for (const int preset_ms : kFrameDelayPresetsMs) {
    auto* action = menu->addAction(field->textFromValue(preset_ms / 1000.0) + field->suffix());
    action->setData(preset_ms);
    action->setCheckable(true);
    QObject::connect(action, &QAction::triggered, field, [field, preset_ms] { field->setValue(preset_ms / 1000.0); });
  }
  QObject::connect(menu, &QMenu::aboutToShow, field, [field, menu] {
    field->interpretText();
    const auto field_ms = std::llround(field->value() * 1000.0);
    for (auto* action : menu->actions()) {
      action->setChecked(action->data().toInt() == field_ms);
    }
  });
  button->setMenu(menu);
  return button;
}

// Persisted settings keys (never rename one).
constexpr const char* kIgnoreNameDelaysKey = "animationPreview/ignoreNameDelays";
constexpr const char* kPlayHiddenLayersKey = "animationPreview/playHiddenLayers";
constexpr const char* kPlayReverseKey = "animationPreview/playReverse";
constexpr const char* kPlaySelectedLayersKey = "animationPreview/playSelectedLayers";
// Shared with the animated export dialogs (ImageSaveOptions::animation_keep_earlier_frames).
constexpr const char* kKeepEarlierFramesKey = "saveOptions/animationKeepEarlierFrames";
constexpr const char* kApplyToAllLayersKey = "animationPreview/applyToAllLayers";
constexpr const char* kNoteClosedKey = "animationPreview/noteClosed";

// The height a window's layout needs at `width`. With the note closed nothing in it wraps,
// and a layout without height-for-width answers -1, so its size hint stands in.
int layout_height_for_width(QLayout& root, int width) {
  const int height = root.totalHeightForWidth(width);
  return height >= 0 ? height : root.totalSizeHint().height();
}

// The info mark beside the Playback title: a plain button that paints its icon centered in
// its own rectangle and the theme's hover fill, so it keeps the size and place
// TitleButtonGroupBox gives it. A QToolButton picks up the app sheet's tool button rules
// (a 26 px minimum height, padding), which made it taller than the title and pushed its
// ring onto the frame line.
class InfoMarkButton final : public QAbstractButton {
public:
  explicit InfoMarkButton(QWidget* parent) : QAbstractButton(parent) {
    setAttribute(Qt::WA_Hover);  // repaint on enter and leave for the hover fill
    setCursor(Qt::PointingHandCursor);
  }

  QSize sizeHint() const override { return size(); }

protected:
  void paintEvent(QPaintEvent*) override {
    QPainter painter(this);
    if (isEnabled() && underMouse()) {
      painter.fillRect(rect(), theme().button_hover_bg);
    }
    // Fetched per paint, so a scheme change repaints it in the new ink.
    const auto pixmap = icon().pixmap(iconSize(), devicePixelRatioF(), isEnabled() ? QIcon::Normal : QIcon::Disabled);
    const QSize size = iconSize();
    painter.drawPixmap(QRect(QPoint((width() - size.width()) / 2, (height() - size.height()) / 2), size), pixmap);
  }
};

// A group box with a small button just right of its title (the Playback group's info mark,
// GitHub issue 666). The style draws the title, so the button is placed against the title's
// rectangle after every geometry, style or text change. The title sits above the frame's top
// line, which runs on under it, so the button sits there too: centered on the title, and
// moved up when needed so its bottom clears the line by a pixel (a mark reaching the line
// covered part of it on Windows). Where the title's rectangle reaches the line (the native
// Windows styles and QMacStyle run the line through the title, so a 12 px mark could not clear
// it; Fusion keeps the title above it), the box takes a top margin of the title's height plus
// one, which puts the line one clear row under the title. Where no sheet places the title (the
// app sheet does that on macOS only), the style then draws the title inside the margin's
// border, so it moves down with the margin and still sits on the line: the box's sheet pins
// it to the top of the margin as well.
// The restyle never runs away (GitHub issue 780: the margin used to follow the title's bottom
// edge, which on Windows grew with every restyle until the stack overflowed): the margin comes
// from the title's height, which no margin changes, a call makes at most the two restyles above,
// and a call that arrives from inside one of them returns at once.
// Both of the window's groups use this class so their titles match.
class TitleButtonGroupBox final : public QGroupBox {
public:
  TitleButtonGroupBox(const QString& title, QWidget* parent) : QGroupBox(title, parent) {}

  void set_title_button(QAbstractButton* button) {
    button_ = button;
    place_button();
  }

protected:
  void resizeEvent(QResizeEvent* event) override {
    QGroupBox::resizeEvent(event);
    place_button();
  }
  void changeEvent(QEvent* event) override {
    QGroupBox::changeEvent(event);
    place_button();
  }
  bool event(QEvent* event) override {
    const bool handled = QGroupBox::event(event);
    if (event->type() == QEvent::Polish || event->type() == QEvent::Show || event->type() == QEvent::LayoutRequest) {
      place_button();
    }
    return handled;
  }

private:
  struct TitleRects {
    QRect label;
    QRect frame;
  };

  [[nodiscard]] TitleRects title_rects() const {
    QStyleOptionGroupBox option;
    initStyleOption(&option);
    return {style()->subControlRect(QStyle::CC_GroupBox, &option, QStyle::SC_GroupBoxLabel, this),
            style()->subControlRect(QStyle::CC_GroupBox, &option, QStyle::SC_GroupBoxFrame, this)};
  }

  // The margin that puts the frame line one clear row under a title of this height.
  void apply_title_margin(int title_height) {
    applied_top_margin_ = title_height + 1;
    auto sheet = QStringLiteral("QGroupBox { margin-top: %1px; }").arg(applied_top_margin_);
    if (title_pinned_) {
      sheet += QStringLiteral(" QGroupBox::title { subcontrol-origin: margin; subcontrol-position: top left; "
                              "left: %1px; }")
                   .arg(title_left_);
    }
    setStyleSheet(sheet);
  }

  void place_button() {
    // setStyleSheet sends StyleChange, and so calls this again, before it returns.
    if (placing_) return;
    placing_ = true;
    auto rects = title_rects();
    // Only once polished: until then the style answers from the rules it cached for the box,
    // so a margin set here could not be measured.
    if (!title().isEmpty() && testAttribute(Qt::WA_WState_Polished)) {
      const bool stale_margin = applied_top_margin_ >= 0 && applied_top_margin_ != rects.label.height() + 1;
      if (stale_margin || (applied_top_margin_ < 0 && rects.label.bottom() >= rects.frame.top())) {
        apply_title_margin(rects.label.height());
        rects = title_rects();
      }
      // Still on the line: the style moved the title down with the margin.
      if (applied_top_margin_ >= 0 && !title_pinned_ && rects.label.bottom() >= rects.frame.top()) {
        title_pinned_ = true;
        title_left_ = rects.label.left();
        apply_title_margin(rects.label.height());
        rects = title_rects();
      }
    }
    if (button_ != nullptr) {
      const auto size = button_->size();
      int top = rects.label.top() + (rects.label.height() - size.height()) / 2;
      // QRect::bottom() is the last row inside: keep one clear row between the mark and the line.
      top = std::max(0, std::min(top, rects.frame.top() - 1 - size.height()));
      button_->move(rects.label.right() + 1, top);
      button_->raise();
    }
    placing_ = false;
  }

  QPointer<QAbstractButton> button_;
  int applied_top_margin_ = -1;
  // The box's own sheet also places the title (styles that draw it inside the margin's border).
  bool title_pinned_ = false;
  int title_left_ = 0;
  bool placing_ = false;
};

}  // namespace

AnimationPreviewWindow::AnimationPreviewWindow(
    std::function<Document*()> document_provider, std::function<void(bool)> visuals_changed,
    std::function<void(std::optional<std::uint32_t>, bool)> apply_frame_time,
    std::function<void()> reverse_selected_layers, std::function<std::vector<LayerId>()> selected_layer_ids,
    QWidget* parent)
    : QDialog(parent),
      provider_(std::move(document_provider)),
      visuals_changed_(std::move(visuals_changed)),
      apply_frame_time_(std::move(apply_frame_time)),
      reverse_selected_layers_(std::move(reverse_selected_layers)),
      selected_layer_ids_(std::move(selected_layer_ids)) {
  setObjectName(QStringLiteral("animationPreviewWindow"));
  setWindowFlag(Qt::Tool, true);
  auto* root = new QVBoxLayout(this);
  auto* content = install_dark_dialog_chrome(*this, root, tr("Animation Preview"));
  content->setSpacing(8);
  // The presets drop-downs: field-faced chevron buttons as tall as the fields beside them
  // (Preferences' interface-scale presets button). The spin style comes last.
  // Qt re-reads a changed sheet only when the dialog or a child is already polished; under
  // the main window's sheet the chrome-only sheet otherwise stays cached and the fields
  // lose their - and + buttons (no field polished itself before the append).
  ensurePolished();
  append_themed_style(*this, ThemedQss(QStringLiteral(R"(
    QDialog#animationPreviewWindow QToolButton#animationFrameDelayPresetsButton,
    QDialog#animationPreviewWindow QToolButton#animationSelectionTimePresetsButton {
      background: @field_bg;
      border: 1px solid @field_inset_border;
      border-top-color: @field_bevel_top;
      border-radius: 0;
      padding: 0;
      min-width: 16px;
      max-width: 16px;
      min-height: 26px;
    }
    QDialog#animationPreviewWindow QToolButton#animationFrameDelayPresetsButton:hover,
    QDialog#animationPreviewWindow QToolButton#animationSelectionTimePresetsButton:hover {
      border-color: @button_hover_border;
    }
    /* The edit area already stops at the + button, so the right padding only has to clear
       the - button (Preferences' interface-scale field): the value sits against it. */
    QDialog#animationPreviewWindow QDoubleSpinBox#animationFrameDelaySpin,
    QDialog#animationPreviewWindow QDoubleSpinBox#animationSelectionTimeSpin {
      padding-right: 30px;
    }
    /* The note (GitHub issue 666): a calm info banner with its mark at the left and a close
       button at the right. The info mark that brings it back (InfoMarkButton) paints itself. */
    QDialog#animationPreviewWindow QFrame#animationPreviewNote {
      background: @info_banner_bg;
      border: 1px solid @info_banner_border;
      border-radius: 3px;
    }
    QDialog#animationPreviewWindow QFrame#animationPreviewNote QLabel {
      background: transparent;
      color: @info_banner_text;
    }
    QDialog#animationPreviewWindow QToolButton#animationPreviewNoteIcon,
    QDialog#animationPreviewWindow QToolButton#animationPreviewNoteCloseButton {
      background: transparent;
      border: 0;
      border-radius: 2px;
      padding: 0;
    }
    QDialog#animationPreviewWindow QToolButton#animationPreviewNoteCloseButton:hover {
      background: @button_hover_bg;
    }
    QDialog#animationPreviewWindow QToolButton#animationFrameDelayPresetsButton::menu-indicator,
    QDialog#animationPreviewWindow QToolButton#animationSelectionTimePresetsButton::menu-indicator {
      image: none;
      width: 0;
    }
  )")) + dialog_spinbox_button_style());

  // Top to bottom: how frames play, then the tools that write frame times into layer
  // names. Each group is a grid: the delay label and field on the first row, the options
  // under the field, and the group's buttons at the right of its last row (GitHub issue 198
  // follow-up, after a contributor's mockup).
  auto* playback_group = new TitleButtonGroupBox(tr("Playback"), this);
  playback_group->setObjectName(QStringLiteral("animationPlaybackGroup"));
  auto* playback_layout = new QGridLayout(playback_group);
  playback_layout->setHorizontalSpacing(8);
  playback_layout->setVerticalSpacing(6);
  playback_layout->setColumnStretch(1, 1);

  auto* delay_label = new QLabel(tr("Default frame delay:"), playback_group);
  delay_label->setObjectName(QStringLiteral("animationFrameDelayLabel"));
  delay_spin_ = new DelaySecondsSpinBox(tr(" s"), playback_group);
  delay_spin_->setObjectName(QStringLiteral("animationFrameDelaySpin"));
  delay_spin_->setToolTip(tr("How long each frame shows when its layer name has no time. Type a value in "
                             "seconds, use the - and + buttons, or pick one from the list. Animated GIF, WebP "
                             "and PNG export use the same default."));
  delay_label->setBuddy(delay_spin_);
  auto* delay_presets = add_delay_presets_button(delay_spin_, QStringLiteral("animationFrameDelayPresetsButton"),
                                                 tr("Frame delay presets"), playback_group);
  // The presets button sits against the field, as its drop-down.
  auto* delay_field = new QHBoxLayout();
  delay_field->setContentsMargins(0, 0, 0, 0);
  delay_field->setSpacing(1);
  delay_field->addWidget(delay_spin_);
  delay_field->addWidget(delay_presets);
  playback_layout->addWidget(delay_label, 0, 0);
  playback_layout->addLayout(delay_field, 0, 1);
  set_default_delay_ms(static_cast<int>(load_image_save_option_defaults().animation_frame_delay_ms), false);

  ignore_name_delays_check_ = new QCheckBox(tr("Ignore delays in layer names"), playback_group);
  ignore_name_delays_check_->setObjectName(QStringLiteral("animationIgnoreNameDelaysCheck"));
  ignore_name_delays_check_->setToolTip(
      tr("Plays every frame for the frame delay above and skips times like \"0.25s\" at the end of "
         "layer names. Preview only: export still uses the times in the names."));
  ignore_name_delays_check_->setChecked(
      app_settings().value(QString::fromLatin1(kIgnoreNameDelaysKey), false).toBool());
  playback_layout->addWidget(ignore_name_delays_check_, 1, 1);

  play_hidden_check_ = new QCheckBox(tr("Play hidden layers"), playback_group);
  play_hidden_check_->setObjectName(QStringLiteral("animationPlayHiddenLayersCheck"));
  // Its tooltip and enabled state: sync_play_hidden_enabled, once both boxes exist.
  play_hidden_check_->setChecked(app_settings().value(QString::fromLatin1(kPlayHiddenLayersKey), false).toBool());
  playback_layout->addWidget(play_hidden_check_, 2, 1);

  // GitHub issue 780: a part of the animation over the rest of the document as it stands.
  play_selected_check_ = new QCheckBox(tr("Play selected layers only"), playback_group);
  play_selected_check_->setObjectName(QStringLiteral("animationPlaySelectedLayersCheck"));
  play_selected_check_->setToolTip(
      tr("Plays only the layers selected in the Layers panel, hidden ones too, and leaves the other "
         "layers as they are. Selecting a group named \"all\" plays the frames inside it. With fewer "
         "than two frames selected, every frame plays. Preview only: export still uses the visible "
         "layers."));
  play_selected_check_->setChecked(app_settings().value(QString::fromLatin1(kPlaySelectedLayersKey), false).toBool());
  playback_layout->addWidget(play_selected_check_, 3, 1);
  sync_play_hidden_enabled();

  // GitHub issue 665: the preview's own order, unlike Reverse Selected Layers below, which
  // reorders the layers (and so the export).
  play_reverse_check_ = new QCheckBox(tr("Play in reverse"), playback_group);
  play_reverse_check_->setObjectName(QStringLiteral("animationPlayReverseCheck"));
  play_reverse_check_->setToolTip(
      tr("Plays the frames from the bottom layer to the top. Preview only: export still writes the top "
         "layer first."));
  play_reverse_check_->setChecked(app_settings().value(QString::fromLatin1(kPlayReverseKey), false).toBool());
  playback_layout->addWidget(play_reverse_check_, 4, 1);

  // GitHub issue 780: frames that stay on screen. Unlike the checkboxes above, the animated
  // exports have this option too, and the setting is theirs.
  keep_earlier_check_ = new QCheckBox(animation_keep_earlier_frames_label(), playback_group);
  keep_earlier_check_->setObjectName(QStringLiteral("animationKeepEarlierFramesCheck"));
  keep_earlier_check_->setToolTip(
      tr("Each frame stays on screen while the later ones play, so the last frame shows them all. The "
         "layers keep their order in the stack. Animated GIF, WebP and PNG export have the same option "
         "and share this setting."));
  keep_earlier_check_->setChecked(app_settings().value(QString::fromLatin1(kKeepEarlierFramesKey), false).toBool());
  playback_layout->addWidget(keep_earlier_check_, 5, 1);

  // The frame counter reads beside Play while it runs. Each group's button row sits a little
  // further from the checkbox above it than the option rows sit from each other (GitHub issue
  // 198 follow-up: Set Time read as part of Apply to all layers).
  constexpr int kButtonRowExtraGap = 6;
  auto* play_row = new QHBoxLayout();
  play_row->setContentsMargins(0, kButtonRowExtraGap, 0, 0);
  play_row->setSpacing(8);
  // Layer > Arrange > Reverse, at hand for frames: duplicate a run, reverse the copies, and the
  // animation plays forward then back (a bounce).
  auto* reverse_button = new QPushButton(tr("Reverse Selected Layers"), playback_group);
  reverse_button->setObjectName(QStringLiteral("animationReverseLayersButton"));
  reverse_button->setToolTip(
      tr("Reverses the order of the selected layers (Layer > Arrange > Reverse). Duplicate a run of frames and "
         "reverse the copies to make a bounce."));
  play_row->addWidget(reverse_button);
  status_label_ = new QLabel(playback_group);
  status_label_->setObjectName(QStringLiteral("animationFrameStatusLabel"));
  status_label_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
  play_row->addWidget(status_label_, 1);
  play_button_ = new QPushButton(tr("Play"), playback_group);
  play_button_->setObjectName(QStringLiteral("animationPlayButton"));
  play_row->addWidget(play_button_);
  playback_layout->addLayout(play_row, 6, 0, 1, 2);
  content->addWidget(playback_group);

  auto* names_group = new TitleButtonGroupBox(tr("Layer names"), this);
  names_group->setObjectName(QStringLiteral("animationFrameTimeGroup"));
  auto* names_layout = new QGridLayout(names_group);
  names_layout->setHorizontalSpacing(8);
  names_layout->setVerticalSpacing(6);
  names_layout->setColumnStretch(1, 1);
  auto* time_label = new QLabel(tr("Frame delay:"), names_group);
  time_label->setObjectName(QStringLiteral("animationSelectionTimeLabel"));
  selection_time_spin_ = new DelaySecondsSpinBox(tr(" s"), names_group);
  selection_time_spin_->setObjectName(QStringLiteral("animationSelectionTimeSpin"));
  selection_time_spin_->setValue(default_delay_ms_ / 1000.0);
  selection_time_spin_->setToolTip(tr("The time Set Time writes at the end of layer names."));
  time_label->setBuddy(selection_time_spin_);
  auto* time_presets = add_delay_presets_button(
      selection_time_spin_, QStringLiteral("animationSelectionTimePresetsButton"), tr("Frame delay presets"),
      names_group);
  auto* time_field = new QHBoxLayout();
  time_field->setContentsMargins(0, 0, 0, 0);
  time_field->setSpacing(1);
  time_field->addWidget(selection_time_spin_);
  time_field->addWidget(time_presets);
  names_layout->addWidget(time_label, 0, 0);
  names_layout->addLayout(time_field, 0, 1);
  all_layers_check_ = new QCheckBox(tr("Apply to all layers"), names_group);
  all_layers_check_->setObjectName(QStringLiteral("animationFrameTimeAllLayersCheck"));
  all_layers_check_->setToolTip(
      tr("Set Time and Remove Time change every top-level layer instead of only the selected ones."));
  all_layers_check_->setChecked(app_settings().value(QString::fromLatin1(kApplyToAllLayersKey), false).toBool());
  names_layout->addWidget(all_layers_check_, 1, 1);
  auto* names_buttons = new QHBoxLayout();
  names_buttons->setContentsMargins(0, kButtonRowExtraGap, 0, 0);
  names_buttons->setSpacing(8);
  names_buttons->addStretch(1);
  auto* set_time_button = new QPushButton(tr("Set Time"), names_group);
  set_time_button->setObjectName(QStringLiteral("animationSetFrameTimeButton"));
  set_time_button->setToolTip(
      tr("Renames the selected layers, or every top-level layer with Apply to all layers, to end with "
         "this frame time, like \"blink 0.25s\"."));
  names_buttons->addWidget(set_time_button);
  auto* remove_time_button = new QPushButton(tr("Remove Time"), names_group);
  remove_time_button->setObjectName(QStringLiteral("animationRemoveFrameTimeButton"));
  remove_time_button->setToolTip(
      tr("Removes the frame time from the end of the selected layers' names, or of every top-level "
         "layer's name with Apply to all layers."));
  names_buttons->addWidget(remove_time_button);
  names_layout->addLayout(names_buttons, 2, 0, 1, 2);
  content->addWidget(names_group);

  // The note (GitHub issue 666): an info banner the user can close; the info mark beside the
  // Playback title shows it again and carries the same text as its tooltip.
  const auto note_text =
      tr("Frames are the top-level layers, top layer first, as animated GIF, WebP and PNG export "
         "writes them. A layer named \"all\" is drawn in every frame instead of being one, and each "
         "layer inside a group named \"all\" is its own frame. A layer name ending in a time, like "
         "\"blink 0.25s\", sets that frame's delay.");
  note_ = new QFrame(this);
  note_->setObjectName(QStringLiteral("animationPreviewNote"));
  auto* note_layout = new QHBoxLayout(note_);
  note_layout->setContentsMargins(8, 6, 4, 6);
  note_layout->setSpacing(8);
  auto* note_icon = new QToolButton(note_);
  note_icon->setObjectName(QStringLiteral("animationPreviewNoteIcon"));
  note_icon->setIcon(info_mark_icon());
  note_icon->setIconSize(QSize(16, 16));
  note_icon->setFixedSize(16, 16);
  note_icon->setFocusPolicy(Qt::NoFocus);
  note_icon->setAttribute(Qt::WA_TransparentForMouseEvents);
  note_layout->addWidget(note_icon, 0, Qt::AlignTop);
  auto* hint = new QLabel(note_text, note_);
  hint->setObjectName(QStringLiteral("animationPreviewHintLabel"));
  hint->setWordWrap(true);
  note_layout->addWidget(hint, 1);
  auto* note_close = new QToolButton(note_);
  note_close->setObjectName(QStringLiteral("animationPreviewNoteCloseButton"));
  note_close->setIcon(dialog_chrome_close_icon());
  note_close->setIconSize(QSize(16, 16));
  note_close->setFixedSize(18, 18);
  note_close->setAutoRaise(true);
  note_close->setFocusPolicy(Qt::NoFocus);
  note_close->setToolTip(tr("Hide this note. The info mark beside Playback shows it again."));
  note_close->setAccessibleName(tr("Hide note"));
  note_layout->addWidget(note_close, 0, Qt::AlignTop);
  content->addWidget(note_);

  note_info_button_ = new InfoMarkButton(playback_group);
  note_info_button_->setObjectName(QStringLiteral("animationPreviewNoteInfoButton"));
  note_info_button_->setIcon(info_mark_icon());
  // About the title text's height, so it fits above the frame line beside it.
  note_info_button_->setIconSize(QSize(12, 12));
  note_info_button_->setFixedSize(16, 12);
  note_info_button_->setFocusPolicy(Qt::NoFocus);
  note_info_button_->setToolTip(note_text);
  note_info_button_->setAccessibleName(tr("Show note"));
  playback_group->set_title_button(note_info_button_);

  delay_label_ = delay_label;
  time_label_ = time_label;

  connect(play_button_, &QPushButton::clicked, this, [this] { toggle_playback(); });
  connect(note_close, &QToolButton::clicked, this, [this] { set_note_closed(true, true); });
  connect(note_info_button_, &QToolButton::clicked, this, [this] { set_note_closed(false, true); });
  // Both name edits stop playback first: the caller pushes an undo snapshot, and one taken
  // mid-play would capture a preview frame's visibility.
  connect(set_time_button, &QPushButton::clicked, this, [this] {
    stop_playback(true);
    selection_time_spin_->interpretText();
    if (apply_frame_time_ != nullptr) {
      apply_frame_time_(static_cast<std::uint32_t>(std::clamp<long long>(
                            std::llround(selection_time_spin_->value() * 1000.0), 0, animation::kMaxFrameDelayMs)),
                        all_layers_check_->isChecked());
    }
  });
  connect(remove_time_button, &QPushButton::clicked, this, [this] {
    stop_playback(true);
    if (apply_frame_time_ != nullptr) {
      apply_frame_time_(std::nullopt, all_layers_check_->isChecked());
    }
  });
  connect(reverse_button, &QPushButton::clicked, this, [this] {
    stop_playback(true);  // the caller's undo snapshot must not capture a preview frame
    if (reverse_selected_layers_ != nullptr) {
      reverse_selected_layers_();
    }
  });
  // The field edits the shared default delay (the animated GIF export dialog reads the
  // same key); the next frame advance picks a change up immediately. valueChanged fires on
  // Return, focus leaving, a step button or a preset (no keyboard tracking).
  connect(delay_spin_, &QDoubleSpinBox::valueChanged, this, [this](double seconds) {
    set_default_delay_ms(static_cast<int>(std::llround(seconds * 1000.0)), true);
  });
  // Ignoring name delays applies from the next frame; a frame-list change restarts playback
  // so the new list takes effect at once.
  connect(ignore_name_delays_check_, &QCheckBox::toggled, this, [](bool checked) {
    app_settings().setValue(QString::fromLatin1(kIgnoreNameDelaysKey), checked);
  });
  connect(play_hidden_check_, &QCheckBox::toggled, this, [this](bool checked) {
    app_settings().setValue(QString::fromLatin1(kPlayHiddenLayersKey), checked);
    if (playing()) {
      stop_playback(true);
      start_playback();
    }
  });
  connect(play_selected_check_, &QCheckBox::toggled, this, [this](bool checked) {
    app_settings().setValue(QString::fromLatin1(kPlaySelectedLayersKey), checked);
    sync_play_hidden_enabled();
    if (playing()) {
      stop_playback(true);
      start_playback();
    }
  });
  // Reversing mid-play keeps the frame on screen and carries on from it the other way. With
  // "Keep earlier frames" the frames kept with it change at once: earlier now means the
  // frames on the other side of it.
  connect(play_reverse_check_, &QCheckBox::toggled, this, [this](bool checked) {
    app_settings().setValue(QString::fromLatin1(kPlayReverseKey), checked);
    if (playing() && checked != frames_reversed_) {
      std::reverse(frames_.begin(), frames_.end());
      frame_index_ = frames_.size() - 1 - frame_index_;
      frames_reversed_ = checked;
      if (keep_earlier_check_->isChecked()) {
        apply_frame_visibility();
      }
      update_frame_status();
    }
  });
  // Mid-play the current frame stays and the earlier ones come or go with the checkbox.
  connect(keep_earlier_check_, &QCheckBox::toggled, this, [this](bool checked) {
    app_settings().setValue(QString::fromLatin1(kKeepEarlierFramesKey), checked);
    if (playing()) {
      apply_frame_visibility();
    }
  });
  connect(all_layers_check_, &QCheckBox::toggled, this, [](bool checked) {
    app_settings().setValue(QString::fromLatin1(kApplyToAllLayersKey), checked);
  });
  timer_.setSingleShot(true);
  connect(&timer_, &QTimer::timeout, this, [this] { advance_frame(); });
  // Return in a delay field only commits the value: a dialog otherwise hands Return to its
  // first auto-default button, which here is Play.
  for (auto* button : findChildren<QPushButton*>()) {
    button->setAutoDefault(false);
    button->setDefault(false);
  }

  // Size to the content rather than a hardcoded height. The hint wraps to a different
  // number of lines depending on the platform's font, and a fixed height cut its last
  // line off in the browser build. totalHeightForWidth asks the layout what the content
  // actually needs at the design width, the same question QWidget::adjustSize asks, and
  // pinning that width as the minimum means the text can never rewrap taller than the
  // height computed here. The rows' own minimum widens it when a font or language needs.
  // A closed note takes no room (GitHub issue 666).
  const bool note_closed = app_settings().value(QString::fromLatin1(kNoteClosedKey), false).toBool();
  note_->setVisible(!note_closed);
  note_info_button_->setVisible(note_closed);
  const int preferred_width = std::max(360, root->minimumSize().width());
  const int needed_height = layout_height_for_width(*root, preferred_width);
  setMinimumSize(preferred_width, needed_height);
  resize(preferred_width, needed_height);
}

void AnimationPreviewWindow::set_note_closed(bool closed, bool persist) {
  if (persist) {
    app_settings().setValue(QString::fromLatin1(kNoteClosedKey), closed);
  }
  note_->setVisible(!closed);
  note_info_button_->setVisible(closed);
  fit_height_to_content();
}

void AnimationPreviewWindow::fit_height_to_content() {
  // The constructor's measure at the current width: the minimum drops first so the window
  // can shrink when the note closes, and rises with it when the note comes back.
  auto* root = layout();
  if (root == nullptr) return;
  root->activate();
  const int width = std::max(this->width(), root->minimumSize().width());
  const int needed_height = layout_height_for_width(*root, width);
  setMinimumHeight(needed_height);
  resize(width, needed_height);
}

void AnimationPreviewWindow::sync_play_hidden_enabled() {
  // Selected layers play hidden or not, so with "Play selected layers only" ticked the box
  // would look like a choice it is not (GitHub issue 780 follow-up). It keeps its tick and its
  // saved setting, which count again as soon as the other box is unticked, and already when
  // fewer than two frames are selected: every frame plays then, as start_playback has it.
  const bool selected_only = play_selected_check_->isChecked();
  play_hidden_check_->setEnabled(!selected_only);
  play_hidden_check_->setToolTip(
      selected_only ? tr("Has no effect while Play selected layers only is ticked: selected layers play even "
                         "when hidden. It applies again when fewer than two frames are selected, because "
                         "every frame plays then.")
                    : tr("Includes hidden top-level layers as frames. Preview only: export still uses the "
                         "visible layers."));
}

void AnimationPreviewWindow::toggle_playback() {
  if (playing()) {
    stop_playback(true);
  } else {
    start_playback();
  }
}

void AnimationPreviewWindow::start_playback() {
  if (playing()) {
    return;
  }
  auto* document = provider_ != nullptr ? provider_() : nullptr;
  if (document == nullptr) {
    return;
  }
  saved_visibility_.clear();
  frames_.clear();
  const auto& layers = std::as_const(*document).layers();
  // Every layer playback may show or hide: the top-level ones and those inside "all" groups.
  const auto save_visibility = [this](const auto& self, const std::vector<Layer>& siblings) -> void {
    for (const auto& layer : siblings) {
      saved_visibility_.emplace_back(layer.id(), layer.visible());
      if (layer.kind() == LayerKind::Group && animation::is_shared_layer_name(layer.name())) {
        self(self, layer.children());
      }
    }
  };
  save_visibility(save_visibility, layers);
  // The animated exports' frames and order (top first), shared "all" layers left as they are.
  const bool include_hidden = play_hidden_check_->isChecked();
  const auto add_frames = [this](const std::vector<animation::AnimationFrameRef>& frames) {
    for (const auto& frame : frames) {
      PreviewFrame entry{frame.layer->id(), {}};
      for (const auto* container : frame.containers) {
        entry.containers.push_back(container->id());
      }
      frames_.push_back(std::move(entry));
    }
  };
  // "Play selected layers only": the frames selected in the Layers panel, hidden ones too (the
  // selection is the choice). A frame counts when its own layer is selected, a layer inside it
  // (a group that is one frame), or an "all" group that holds it. Fewer than two leave nothing
  // to cycle, so every frame plays as without the option.
  if (play_selected_check_->isChecked() && selected_layer_ids_ != nullptr) {
    const auto selected_ids = selected_layer_ids_();
    const auto is_selected = [&selected_ids](const Layer& layer) {
      return std::find(selected_ids.begin(), selected_ids.end(), layer.id()) != selected_ids.end();
    };
    const auto holds_selected = [&is_selected](const auto& self, const Layer& layer) -> bool {
      if (is_selected(layer)) return true;
      return std::any_of(layer.children().begin(), layer.children().end(),
                         [&](const Layer& child) { return self(self, child); });
    };
    auto selected_frames = animation::animation_frames(layers, true);
    std::erase_if(selected_frames, [&](const animation::AnimationFrameRef& frame) {
      return !holds_selected(holds_selected, *frame.layer) &&
             std::none_of(frame.containers.begin(), frame.containers.end(),
                          [&](const Layer* container) { return is_selected(*container); });
    });
    if (selected_frames.size() >= 2) {
      add_frames(selected_frames);
    }
  }
  if (frames_.empty()) {
    add_frames(animation::animation_frames(layers, include_hidden));
  }
  if (frames_.empty()) {
    saved_visibility_.clear();
    status_label_->setText(include_hidden ? tr("No layers") : tr("No visible layers"));
    return;
  }
  frames_reversed_ = play_reverse_check_->isChecked();
  if (frames_reversed_) {
    std::reverse(frames_.begin(), frames_.end());
  }
  playback_document_ = document;
  frame_index_ = 0;
  update_playback_controls();
  show_current_frame();
}

void AnimationPreviewWindow::stop_playback(bool restore_visibility) {
  timer_.stop();
  if (playback_document_ == nullptr) {
    return;
  }
  auto* document = playback_document_;
  // Restore only while the playback document is verifiably the live active one; a
  // mismatch means a lifecycle path was missed and the pointer cannot be trusted.
  const bool restore = restore_visibility && provider_ != nullptr && provider_() == document;
  if (restore) {
    restore_authored_visibility(*document, *document);
  }
  playback_document_ = nullptr;
  if (restore && visuals_changed_ != nullptr) {
    visuals_changed_(true);
  }
  saved_visibility_.clear();
  frames_.clear();
  frames_reversed_ = false;
  frame_index_ = 0;
  update_playback_controls();
}

void AnimationPreviewWindow::restore_authored_visibility(const Document& source, Document& target) const {
  if (playback_document_ != &source) return;
  for (const auto& [id, visible] : saved_visibility_) {
    if (auto* layer = target.find_layer(id); layer != nullptr) {
      layer->set_visible(visible);
    }
  }
}

void AnimationPreviewWindow::stop_playback_for(const Document* document) {
  if (playback_document_ != nullptr && playback_document_ == document) {
    stop_playback(true);
  }
}

void AnimationPreviewWindow::advance_frame() {
  if (playback_document_ == nullptr) {
    return;
  }
  auto* document = provider_ != nullptr ? provider_() : nullptr;
  if (document != playback_document_) {
    stop_playback(false);
    return;
  }
  // Layers deleted mid-play drop out of the cycle.
  std::erase_if(frames_, [&](const PreviewFrame& frame) {
    return std::as_const(*document).find_layer(frame.id) == nullptr;
  });
  if (frames_.empty()) {
    stop_playback(true);
    return;
  }
  frame_index_ = (frame_index_ + 1) % frames_.size();
  show_current_frame();
}

void AnimationPreviewWindow::show_current_frame() {
  apply_frame_visibility();
  update_frame_status();
  timer_.start(current_frame_delay_ms());
}

void AnimationPreviewWindow::apply_frame_visibility() {
  auto* document = playback_document_;
  if (document == nullptr || frames_.empty()) return;
  // The current frame and the "all" groups holding it show, the other frames hide, and
  // everything else (shared layers, clipped layers, frames that are not playing) keeps its own
  // visibility. "Keep earlier frames" shows the frames played before the current one too
  // (frames_ is in play order), as animation::animation_frame_stack draws them for export.
  const std::size_t first_shown = keep_earlier_check_->isChecked() ? 0 : frame_index_;
  const auto shown_frame = [this, first_shown](LayerId id) {
    for (auto index = first_shown; index <= frame_index_; ++index) {
      const auto& frame = frames_[index];
      if (frame.id == id || std::find(frame.containers.begin(), frame.containers.end(), id) != frame.containers.end()) {
        return true;
      }
    }
    return false;
  };
  const auto is_frame = [this](LayerId id) {
    return std::any_of(frames_.begin(), frames_.end(), [id](const PreviewFrame& frame) { return frame.id == id; });
  };
  for (const auto& [id, visible] : saved_visibility_) {
    if (auto* layer = document->find_layer(id); layer != nullptr) {
      layer->set_visible(shown_frame(id) || (!is_frame(id) && visible));
    }
  }
  if (visuals_changed_ != nullptr) {
    visuals_changed_(false);
  }
}

void AnimationPreviewWindow::update_frame_status() {
  if (frames_.empty()) return;
  const auto number = frames_reversed_ ? frames_.size() - frame_index_ : frame_index_ + 1;
  status_label_->setText(tr("Frame %1/%2").arg(number).arg(frames_.size()));
}

std::uint32_t AnimationPreviewWindow::frame_delay_ms(std::size_t index) const {
  const auto default_ms = static_cast<std::uint32_t>(default_delay_ms_);
  if (playback_document_ == nullptr || index >= frames_.size() || ignore_name_delays_check_->isChecked()) {
    return default_ms;
  }
  const auto* layer = std::as_const(*playback_document_).find_layer(frames_[index].id);
  return layer == nullptr ? default_ms : animation::parse_layer_name_delay_ms(layer->name()).value_or(default_ms);
}

int AnimationPreviewWindow::current_frame_delay_ms() const {
  return std::max(kMinimumFrameDelayMs, static_cast<int>(frame_delay_ms(frame_index_)));
}

void AnimationPreviewWindow::update_playback_controls() {
  play_button_->setText(playing() ? tr("Stop") : tr("Play"));
  if (!playing()) {
    status_label_->clear();
  }
}

void AnimationPreviewWindow::set_default_delay_ms(int delay_ms, bool persist) {
  delay_ms = std::clamp(delay_ms, 0, static_cast<int>(animation::kMaxFrameDelayMs));
  const bool changed = delay_ms != default_delay_ms_;
  default_delay_ms_ = delay_ms;
  {
    const QSignalBlocker block(delay_spin_);
    delay_spin_->setValue(delay_ms / 1000.0);
  }
  if (persist && changed) {
    app_settings().setValue(QStringLiteral("saveOptions/animationFrameDelayMs"), delay_ms);
    app_settings().setValue(QStringLiteral("saveOptions/gifFrameDelayCs"),
                            std::clamp((delay_ms + 5) / 10, 0, 0xffff));
  }
}

void AnimationPreviewWindow::showEvent(QShowEvent* event) {
  // The two delay labels share one width so both fields start at the same x; measured here,
  // once the labels carry their styled font.
  const int label_width = std::max(delay_label_->sizeHint().width(), time_label_->sizeHint().width());
  delay_label_->setMinimumWidth(label_width);
  time_label_->setMinimumWidth(label_width);
  QDialog::showEvent(event);
}

void AnimationPreviewWindow::changeEvent(QEvent* event) {
  QDialog::changeEvent(event);
  if (event->type() == QEvent::ActivationChange && isActiveWindow() && keep_earlier_check_ != nullptr) {
    keep_earlier_check_->setChecked(
        app_settings().value(QString::fromLatin1(kKeepEarlierFramesKey), keep_earlier_check_->isChecked()).toBool());
  }
}

void AnimationPreviewWindow::done(int result) {
  stop_playback(true);
  QDialog::done(result);
}

}  // namespace patchy::ui
