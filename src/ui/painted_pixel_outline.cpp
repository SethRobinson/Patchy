#include "ui/painted_pixel_outline.hpp"

#include "ui/app_settings.hpp"
#include "ui/color_panel.hpp"
#include "ui/dialog_utils.hpp"
#include "ui/theme_palette.hpp"
#include "ui/theme_qss.hpp"

#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

namespace patchy::ui {
namespace {

// Persisted identifiers, never renamed.
constexpr auto kColorKey = "view/paintedPixelOutlineColor";
constexpr auto kWidthKey = "view/paintedPixelOutlineWidth";

}  // namespace

QColor painted_pixel_outline_color(const PaintedPixelOutlineStyle& style) {
  return style.color.value_or(theme().canvas_snap_guide);
}

PaintedPixelOutlineStyle load_painted_pixel_outline_style() {
  const auto settings = app_settings();
  PaintedPixelOutlineStyle style;
  if (auto color = settings.value(QLatin1String(kColorKey)).value<QColor>(); color.isValid()) {
    color.setAlpha(255);
    style.color = color;
  }
  style.width = std::clamp(settings.value(QLatin1String(kWidthKey), kDefaultPaintedPixelOutlineWidth).toInt(),
                           kMinPaintedPixelOutlineWidth, kMaxPaintedPixelOutlineWidth);
  return style;
}

void save_painted_pixel_outline_style(const PaintedPixelOutlineStyle& style) {
  auto settings = app_settings();
  if (style.color.has_value()) {
    settings.setValue(QLatin1String(kColorKey), *style.color);
  } else {
    settings.remove(QLatin1String(kColorKey));
  }
  settings.setValue(QLatin1String(kWidthKey), style.width);
}

std::optional<PaintedPixelOutlineStyle> request_painted_pixel_outline_options(
    QWidget* parent, const PaintedPixelOutlineStyle& initial,
    std::function<void(const PaintedPixelOutlineStyle&)> changed) {
  QDialog dialog(parent);
  dialog.setObjectName(QStringLiteral("paintedPixelOutlineOptionsDialog"));
  auto* root = new QVBoxLayout(&dialog);
  auto* content = install_dark_dialog_chrome(dialog, root, QObject::tr("Painted Pixel Outline Options"));

  auto* intro = new QLabel(QObject::tr("The outline only shows on screen. It is never part of the image."), &dialog);
  intro->setObjectName(QStringLiteral("paintedPixelOutlineIntro"));
  content->addWidget(intro);

  auto style = initial;
  auto* form = new QFormLayout();
  auto* color_button = new QPushButton(&dialog);
  color_button->setObjectName(QStringLiteral("paintedPixelOutlineColorButton"));
  color_button->setAccessibleName(QObject::tr("Outline color"));
  form->addRow(QObject::tr("Color:"), color_button);
  auto* width_spin = new QSpinBox(&dialog);
  width_spin->setObjectName(QStringLiteral("paintedPixelOutlineWidthSpin"));
  width_spin->setRange(kMinPaintedPixelOutlineWidth, kMaxPaintedPixelOutlineWidth);
  width_spin->setSuffix(QObject::tr(" px"));
  width_spin->setValue(style.width);
  width_spin->setToolTip(QObject::tr("Width on screen, the same at every zoom"));
  show_dialog_spin_step_buttons(width_spin);
  form->addRow(QObject::tr("Width:"), width_spin);
  content->addLayout(form);

  const auto show_color = [color_button, &style] {
    set_themed_style(*color_button, color_button_style(painted_pixel_outline_color(style)));
  };
  const auto notify = [&style, &changed] {
    if (changed) {
      changed(style);
    }
  };
  show_color();
  QObject::connect(color_button, &QPushButton::clicked, &dialog, [&dialog, &style, show_color, notify] {
    const auto previous = style.color;
    const auto apply = [&style, show_color, notify](std::optional<QColor> color) {
      if (color.has_value()) {
        color->setAlpha(255);
      }
      style.color = color;
      show_color();
      notify();
    };
    const auto chosen = request_patchy_color(&dialog, painted_pixel_outline_color(style),
                                             QObject::tr("Painted Pixel Outline Color"),
                                             [apply](QColor color) { apply(color); });
    apply(chosen.has_value() ? chosen : previous);
  });
  QObject::connect(width_spin, &QSpinBox::valueChanged, &dialog, [&style, notify](int width) {
    style.width = width;
    notify();
  });

  auto* buttons = new QDialogButtonBox(
      QDialogButtonBox::Ok | QDialogButtonBox::Cancel | QDialogButtonBox::RestoreDefaults, &dialog);
  buttons->setObjectName(QStringLiteral("paintedPixelOutlineButtonBox"));
  QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
  QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
  QObject::connect(buttons->button(QDialogButtonBox::RestoreDefaults), &QPushButton::clicked, &dialog,
                   [&style, width_spin, show_color, notify] {
                     style = PaintedPixelOutlineStyle{};
                     const QSignalBlocker blocker(width_spin);
                     width_spin->setValue(style.width);
                     show_color();
                     notify();
                   });
  content->addSpacing(4);
  content->addWidget(buttons);

  if (exec_dialog(dialog) != QDialog::Accepted) {
    return std::nullopt;
  }
  return style;
}

}  // namespace patchy::ui
