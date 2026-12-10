#include "ui/layer_style_dialog_controls.hpp"
#include "ui/angle_dial.hpp"
#include "ui/dialog_utils.hpp"
#include "ui/layer_menu_icons.hpp"
#include "ui/theme_qss.hpp"
#include <QAbstractButton>
#include <QButtonGroup>
#include <QEvent>
#include <QFontMetrics>
#include <QFrame>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QRadioButton>
#include <QSpinBox>
#include <QStyle>
#include <QStyleOptionGroupBox>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>

#include <algorithm>

namespace patchy::ui::layer_style_detail {
void update_color_preview_label(QWidget* widget, int red, int green, int blue) {
  set_themed_style(*widget, QStringLiteral("%1 { background: rgb(%2, %3, %4); border: 1px solid @swatch_border; }")
                           .arg(widget->metaObject()->className())
                           .arg(red)
                           .arg(green)
                           .arg(blue));
}

QString page_title(QString text) {
  return text.replace(QLatin1Char('&'), QStringLiteral("&&"));
}

namespace {

constexpr int kPageTitleIconSize = 16;
constexpr int kPageTitleIconGap = 4;
// The left padding the app sheet gives QGroupBox::title (main_window_theme.cpp).
constexpr int kGroupTitlePadding = 3;
constexpr char kPageTitleIconProperty[] = "patchyTitleIcon";

// Keeps a page heading's mark on the heading: before the text, centered on its height, also
// after the group is resized or its font or style changes.
class PageTitleIconPlacer final : public QObject {
public:
  PageTitleIconPlacer(QGroupBox* group, IconMark* mark) : QObject(group), group_(group), mark_(mark) {
    group->installEventFilter(this);
    place();
  }

  bool eventFilter(QObject* watched, QEvent* event) override {
    switch (event->type()) {
      case QEvent::Resize:
      case QEvent::Show:
        place();
        break;
      case QEvent::Polish:
      case QEvent::StyleChange:
      case QEvent::FontChange:
      case QEvent::LayoutDirectionChange:
      case QEvent::LanguageChange:
        // The group handles the event after this filter: measure once it has.
        QTimer::singleShot(0, this, [this] { place(); });
        break;
      default:
        break;
    }
    return QObject::eventFilter(watched, event);
  }

private:
  void place() {
    QStyleOptionGroupBox option;
    option.initFrom(group_);
    option.text = group_->title();
    option.lineWidth = 1;
    option.midLineWidth = 0;
    option.textAlignment = Qt::Alignment(group_->alignment());
    option.subControls = QStyle::SC_GroupBoxFrame | QStyle::SC_GroupBoxLabel;
    const auto title =
        group_->style()->subControlRect(QStyle::CC_GroupBox, &option, QStyle::SC_GroupBoxLabel, group_);
    if (!title.isValid()) {
      return;
    }
    // A style reports the title with its padding or without: either way the mark takes the
    // slot the sheet's extra left padding opened before the text.
    const int text_width =
        group_->fontMetrics().horizontalAdvance(QString(group_->title()).replace(QStringLiteral("&&"), QStringLiteral("&")));
    const bool padded = title.width() >= text_width + kPageTitleIconSize + kPageTitleIconGap;
    const int left =
        padded ? title.left() + kGroupTitlePadding : title.left() - kPageTitleIconGap - kPageTitleIconSize;
    const int top = title.top() + (title.height() - kPageTitleIconSize) / 2;
    mark_->move(std::max(0, left), std::max(0, top));
    mark_->raise();
  }

  QGroupBox* group_;
  IconMark* mark_;
};

}  // namespace

void set_page_title_icon(QGroupBox* group, const QIcon& icon) {
  if (group == nullptr || icon.isNull()) {
    return;
  }
  // Room for the mark before the title's text. The property keeps the rule off the groups
  // nested in this one (a page's Gradient box).
  group->setProperty(kPageTitleIconProperty, true);
  group->setStyleSheet(QStringLiteral("QGroupBox[%1=\"true\"]::title { padding-left: %2px; }")
                           .arg(QLatin1String(kPageTitleIconProperty))
                           .arg(kGroupTitlePadding + kPageTitleIconSize + kPageTitleIconGap));
  auto* mark = new IconMark(icon, QSize(kPageTitleIconSize, kPageTitleIconSize), group);
  mark->setObjectName(QStringLiteral("layerStylePageIcon"));
  new PageTitleIconPlacer(group, mark);
}

RgbColor RgbColorRowWidgets::value() const {
    return RgbColor{static_cast<std::uint8_t>(red->value()), static_cast<std::uint8_t>(green->value()),
                    static_cast<std::uint8_t>(blue->value())};
}

void RgbColorRowWidgets::set_value(RgbColor color) const {
    red->setValue(color.red);
    green->setValue(color.green);
    blue->setValue(color.blue);
}

void RgbColorRowWidgets::update_preview() const {
    update_color_preview_label(preview, red->value(), green->value(), blue->value());
}

QString slider_object_name(QString spin_object_name) {
    if (spin_object_name.endsWith(QStringLiteral("Spin"))) {
      spin_object_name.chop(4);
    }
    return spin_object_name + QStringLiteral("Slider");
}
QSpinBox* add_slider_spin_row(QFormLayout* form, QWidget* parent, const QString& label,
                                                   const QString& spin_object_name, int minimum, int maximum,
                                                   int value, const QString& suffix, int spin_width,
                                                   int slider_maximum) {
    return add_dialog_slider_spin_row(form, parent, label, slider_object_name(spin_object_name),
                                      spin_object_name, minimum, maximum, value, suffix, spin_width,
                                      /*row_spacing=*/8, /*step_buttons=*/true, slider_maximum);
}
  // Effect sizes and distances: most picks are small, so the slider gives the
  // low end most of its track (SliderCurve::FineLowEnd).
QSpinBox* add_size_slider_spin_row(QFormLayout* form, QWidget* parent, const QString& label,
                                                        const QString& spin_object_name, int minimum,
                                                        int maximum, int value,
                                                        int slider_maximum) {
    return add_dialog_slider_spin_row(form, parent, label, slider_object_name(spin_object_name),
                                      spin_object_name, minimum, maximum, value, {}, 72,
                                      /*row_spacing=*/8, /*step_buttons=*/true, slider_maximum,
                                      SliderCurve::FineLowEnd);
}
namespace {
// The field and its - / + pair at the right end of `row_layout`, where the
// slider rows put theirs, so a page's number fields share one column.
void add_angle_field(QHBoxLayout* row_layout, QSpinBox* spin, const QString& label) {
    auto* field_layout = new QHBoxLayout();
    field_layout->setContentsMargins(0, 0, 0, 0);
    field_layout->setSpacing(2);
    field_layout->addWidget(spin);
    row_layout->addLayout(field_layout);
    // Level with the row's label, not centered on the taller dial.
    row_layout->setAlignment(field_layout, Qt::AlignTop);
    add_spin_step_buttons(spin, field_layout, label);
}

QSpinBox* make_angle_spin(QWidget* row, const QString& object_name, int minimum, int maximum, int value) {
    auto* spin = new QSpinBox(row);
    spin->setObjectName(object_name);
    spin->setRange(minimum, maximum);
    spin->setValue(value);
    configure_dialog_spinbox(spin, 72);
    return spin;
}
}  // namespace

QSpinBox* add_angle_spin_row(QFormLayout* form, QWidget* parent, const QString& label,
                             const QString& spin_object_name, int minimum, int maximum, int value) {
    auto* row = new QWidget(parent);
    auto* row_layout = new QHBoxLayout(row);
    row_layout->setContentsMargins(0, 0, 0, 0);
    row_layout->setSpacing(8);
    auto* dial = new AngleDial(AngleDial::Mode::Angle, row);
    dial->setObjectName(angle_dial_object_name(spin_object_name));
    auto* spin = make_angle_spin(row, spin_object_name, minimum, maximum, value);
    row_layout->addWidget(dial);
    row_layout->addStretch(1);
    add_angle_field(row_layout, spin, label);
    bind_angle_dial(*dial, *spin);
    form->addRow(label, row);
    return spin;
}

AngleAltitudeSpins add_angle_altitude_rows(QFormLayout* form, QWidget* parent, const QString& angle_object_name,
                                           int angle, const QString& altitude_object_name, int altitude) {
    const auto angle_label = QObject::tr("Angle:");
    const auto altitude_label = QObject::tr("Altitude:");
    auto* angle_row = new QWidget(parent);
    auto* angle_layout = new QHBoxLayout(angle_row);
    angle_layout->setContentsMargins(0, 0, 0, 0);
    angle_layout->setSpacing(8);
    auto* dial = new AngleDial(AngleDial::Mode::AngleAltitude, angle_row);
    dial->setObjectName(angle_dial_object_name(angle_object_name));
    AngleAltitudeSpins spins;
    spins.angle = make_angle_spin(angle_row, angle_object_name, -180, 180, angle);
    angle_layout->addWidget(dial);
    angle_layout->addStretch(1);
    add_angle_field(angle_layout, spins.angle, angle_label);
    form->addRow(angle_label, angle_row);

    auto* altitude_row = new QWidget(parent);
    auto* altitude_layout = new QHBoxLayout(altitude_row);
    altitude_layout->setContentsMargins(0, 0, 0, 0);
    altitude_layout->setSpacing(8);
    spins.altitude = make_angle_spin(altitude_row, altitude_object_name, 0, 90, altitude);
    altitude_layout->addStretch(1);
    add_angle_field(altitude_layout, spins.altitude, altitude_label);
    form->addRow(altitude_label, altitude_row);
    bind_angle_dial(*dial, *spins.angle, spins.altitude);
    return spins;
}

// A two-choice setting shown as a pair of radio buttons (Bevel Direction, Inner
// Glow Source). The buttons carry the object names; the row is the form field.
TwoChoiceRadios make_two_choice_radios(QWidget* parent, const QString& first_text,
                                       const QString& first_object_name, const QString& second_text,
                                       const QString& second_object_name, bool first_checked) {
    TwoChoiceRadios radios;
    radios.row = new QWidget(parent);
    auto* layout = new QHBoxLayout(radios.row);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(16);
    radios.first = new QRadioButton(first_text, radios.row);
    radios.first->setObjectName(first_object_name);
    radios.second = new QRadioButton(second_text, radios.row);
    radios.second->setObjectName(second_object_name);
    auto* group = new QButtonGroup(radios.row);
    group->addButton(radios.first);
    group->addButton(radios.second);
    (first_checked ? radios.first : radios.second)->setChecked(true);
    layout->addWidget(radios.first);
    layout->addWidget(radios.second);
    layout->addStretch(1);
    return radios;
}

void TwoChoiceRadios::set_first(bool first_checked) const {
    (first_checked ? first : second)->setChecked(true);
}

// A titled section inside a page's form: a line, then the bold title, both
// spanning the row, so every field stays in the page's one label column.
QLabel* add_form_section(QFormLayout* form, QWidget* parent, const QString& title,
                         const QString& object_name) {
    auto* separator = new QFrame(parent);
    separator->setObjectName(object_name + QStringLiteral("Separator"));
    separator->setFrameShape(QFrame::HLine);
    separator->setFrameShadow(QFrame::Plain);
    form->addRow(separator);
    if (title.isEmpty()) {
      return nullptr;
    }
    auto* label = new QLabel(title, parent);
    label->setObjectName(object_name);
    auto font = label->font();
    font.setBold(true);
    label->setFont(font);
    form->addRow(label);
    return label;
}

  // The "Color:" form row: a swatch button that opens the color picker, then
  // R/G/B number fields. Widgets follow the shared naming scheme
  // (<prefix>RedSpin/<prefix>GreenSpin/<prefix>BlueSpin/<prefix>ColorPreview).
RgbColorRowWidgets make_color_rows(QFormLayout* form, QWidget* group,
                                                 const QString& object_prefix, RgbColor initial) {
    RgbColorRowWidgets rows;
    auto* color_row = new QWidget(group);
    auto* color_layout = new QHBoxLayout(color_row);
    color_layout->setContentsMargins(0, 0, 0, 0);
    color_layout->setSpacing(6);
    rows.row_container = color_row;
    auto* preview = new QPushButton(color_row);
    preview->setObjectName(object_prefix + QStringLiteral("ColorPreview"));
    preview->setFixedSize(34, 24);
    preview->setToolTip(QObject::tr("Choose Color..."));
    preview->setAccessibleName(QObject::tr("Choose Color..."));
    color_layout->addWidget(preview);
    color_layout->addSpacing(6);
    const auto add_channel = [&](const QString& label, const QString& accessible, const QString& name,
                                 std::uint8_t value) {
      auto* channel_label = new QLabel(label, color_row);
      auto* spin = new QSpinBox(color_row);
      spin->setObjectName(object_prefix + name);
      spin->setRange(0, 255);
      spin->setValue(value);
      spin->setAccessibleName(accessible);
      configure_dialog_spinbox(spin, 54);
      channel_label->setBuddy(spin);
      color_layout->addWidget(channel_label);
      color_layout->addWidget(spin);
      return spin;
    };
    rows.red = add_channel(QObject::tr("R:"), QObject::tr("Red"), QStringLiteral("RedSpin"), initial.red);
    rows.green =
        add_channel(QObject::tr("G:"), QObject::tr("Green"), QStringLiteral("GreenSpin"), initial.green);
    rows.blue = add_channel(QObject::tr("B:"), QObject::tr("Blue"), QStringLiteral("BlueSpin"), initial.blue);
    color_layout->addStretch(1);
    rows.preview = preview;
    rows.picker = preview;
    rows.update_preview();
    form->addRow(QObject::tr("Color:"), color_row);
    return rows;
}

}
