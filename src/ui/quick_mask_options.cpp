#include "ui/quick_mask_options.hpp"

#include "ui/app_settings.hpp"
#include "ui/color_panel.hpp"
#include "ui/dialog_utils.hpp"
#include "ui/theme_qss.hpp"

#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QPushButton>
#include <QRadioButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

namespace patchy::ui {
namespace {

// Persisted identifiers, never renamed. The first one predates the dialog.
constexpr auto kSelectedAreasKey = "tools/quickMaskSelectedAreas";
constexpr auto kColorKey = "tools/quickMaskColor";
constexpr auto kOpacityKey = "tools/quickMaskOpacity";

// The sentences the status bar and the Quick Mask chip already use for the two directions.
QString paint_hint(bool selected_areas) {
  return selected_areas
             ? QCoreApplication::translate("patchy::ui::MainWindow",
                                           "Paint black to select, white to mask, or gray for partial selection.")
             : QCoreApplication::translate("patchy::ui::MainWindow",
                                           "Paint white to select, black to mask, or gray for partial selection.");
}

}  // namespace

QuickMaskOptions load_quick_mask_options() {
  const auto settings = app_settings();
  QuickMaskOptions options;
  options.selected_areas = settings.value(QLatin1String(kSelectedAreasKey), false).toBool();
  if (auto color = QColor::fromString(settings.value(QLatin1String(kColorKey)).toString()); color.isValid()) {
    color.setAlpha(255);
    options.color = color;
  }
  options.opacity =
      std::clamp(settings.value(QLatin1String(kOpacityKey), kDefaultQuickMaskOpacity).toInt(), 0, 100);
  return options;
}

void save_quick_mask_options(const QuickMaskOptions& options) {
  auto settings = app_settings();
  settings.setValue(QLatin1String(kSelectedAreasKey), options.selected_areas);
  settings.setValue(QLatin1String(kColorKey), options.color.name(QColor::HexRgb));
  settings.setValue(QLatin1String(kOpacityKey), std::clamp(options.opacity, 0, 100));
}

std::optional<QuickMaskOptions> request_quick_mask_options(QWidget* parent, const QuickMaskOptions& initial,
                                                           std::function<void(const QuickMaskOptions&)> changed) {
  QDialog dialog(parent);
  dialog.setObjectName(QStringLiteral("quickMaskOptionsDialog"));
  auto* root = new QVBoxLayout(&dialog);
  auto* content = install_dark_dialog_chrome(dialog, root, QObject::tr("Quick Mask Options"));

  auto options = initial;
  options.color.setAlpha(255);
  options.opacity = std::clamp(options.opacity, 0, 100);

  // Which areas the tint marks. Black paint always adds tint, so the choice is also the
  // paint direction; the hint under the two options says it.
  auto* masked_radio = new QRadioButton(QObject::tr("Tint the masked areas"), &dialog);
  masked_radio->setObjectName(QStringLiteral("quickMaskOptionsMaskedRadio"));
  auto* selected_radio = new QRadioButton(QObject::tr("Tint the selected areas"), &dialog);
  selected_radio->setObjectName(QStringLiteral("quickMaskOptionsSelectedRadio"));
  (options.selected_areas ? selected_radio : masked_radio)->setChecked(true);
  content->addWidget(masked_radio);
  content->addWidget(selected_radio);
  auto* hint = new QLabel(paint_hint(options.selected_areas), &dialog);
  hint->setObjectName(QStringLiteral("quickMaskOptionsHint"));
  hint->setWordWrap(true);
  content->addWidget(hint);
  content->addSpacing(4);

  auto* form = new QFormLayout();
  auto* color_button = new QPushButton(&dialog);
  color_button->setObjectName(QStringLiteral("quickMaskOptionsColorButton"));
  color_button->setAccessibleName(QObject::tr("Quick Mask color"));
  color_button->setAutoDefault(false);
  form->addRow(QObject::tr("Color:"), color_button);
  auto* opacity_spin = add_dialog_slider_spin_row(form, &dialog, QObject::tr("Opacity:"),
                                                  QStringLiteral("quickMaskOptionsOpacitySlider"),
                                                  QStringLiteral("quickMaskOptionsOpacitySpin"), 0, 100,
                                                  options.opacity, QStringLiteral("%"));
  content->addLayout(form);

  const auto show_color = [color_button, &options] {
    set_themed_style(*color_button, color_button_style(options.color));
  };
  const auto notify = [&options, &changed] {
    if (changed) {
      changed(options);
    }
  };
  show_color();
  QObject::connect(selected_radio, &QRadioButton::toggled, &dialog, [&options, hint, notify](bool selected) {
    if (options.selected_areas == selected) {
      return;
    }
    options.selected_areas = selected;
    hint->setText(paint_hint(selected));
    notify();
  });
  QObject::connect(color_button, &QPushButton::clicked, &dialog, [&dialog, &options, show_color, notify] {
    // The picker previews as it goes; its Cancel puts the color it opened with back.
    const auto previous = options.color;
    const auto apply = [&options, show_color, notify](QColor color) {
      color.setAlpha(255);
      if (options.color == color) {
        return;
      }
      options.color = color;
      show_color();
      notify();
    };
    const auto chosen = request_patchy_color(&dialog, previous, QObject::tr("Quick Mask Color"), apply);
    apply(chosen.value_or(previous));
  });
  QObject::connect(opacity_spin, &QSpinBox::valueChanged, &dialog, [&options, notify](int opacity) {
    if (options.opacity == opacity) {
      return;
    }
    options.opacity = opacity;
    notify();
  });

  auto* buttons = new QDialogButtonBox(
      QDialogButtonBox::Ok | QDialogButtonBox::Cancel | QDialogButtonBox::RestoreDefaults, &dialog);
  buttons->setObjectName(QStringLiteral("quickMaskOptionsButtonBox"));
  QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
  QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
  QObject::connect(buttons->button(QDialogButtonBox::RestoreDefaults), &QPushButton::clicked, &dialog,
                   [&options, masked_radio, selected_radio, opacity_spin, hint, show_color, notify] {
                     if (options == QuickMaskOptions{}) {
                       return;
                     }
                     options = QuickMaskOptions{};
                     {
                       const QSignalBlocker masked_blocker(masked_radio);
                       const QSignalBlocker selected_blocker(selected_radio);
                       masked_radio->setChecked(true);
                     }
                     hint->setText(paint_hint(false));
                     // The slider follows the field. The field's handler sees the value the
                     // options already hold and stays quiet: one notify carries all three.
                     opacity_spin->setValue(options.opacity);
                     show_color();
                     notify();
                   });
  content->addSpacing(4);
  content->addWidget(buttons);

  if (exec_dialog(dialog) != QDialog::Accepted) {
    return std::nullopt;
  }
  return options;
}

}  // namespace patchy::ui
