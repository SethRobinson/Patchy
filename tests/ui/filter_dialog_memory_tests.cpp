// GitHub issue 846: the filter dialogs open with the settings they last applied (Reset goes to
// the catalog defaults, Cancel keeps nothing, a Smart Filter edit keeps its entry's values),
// and a dialog preview of a large layer at 100% shows the full-size result, matching what
// Apply puts on the canvas. docs/filters-gallery.md "Remembered dialog settings" and "Direct
// filter dialog preview".

#include "core/document.hpp"
#include "core/layer.hpp"
#include "core/pixel_buffer.hpp"
#include "core/smart_filter.hpp"
#include "core/smart_object.hpp"
#include "filters/filter_registry.hpp"
#include "test_harness.hpp"
#include "ui/app_settings.hpp"
#include "ui/filter_dialog_memory.hpp"
#include "ui/filter_workflows.hpp"
#include "ui/main_window.hpp"
#include "ui/zoomable_image_preview.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

#include <QAction>
#include <QApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QImage>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QScopeGuard>
#include <QToolButton>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <iostream>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace {

using namespace patchy::test::ui;
using patchy::ui::MainWindowTestAccess;

const QString kKey = QString::fromLatin1(patchy::ui::kFilterDialogLastSettingsKey);

double number_at(const patchy::FilterInvocation& invocation, const std::string& key) {
  const auto found = invocation.parameters.find(key);
  if (found == invocation.parameters.end()) {
    return std::nan("");
  }
  if (const auto* number = std::get_if<double>(&found->second); number != nullptr) {
    return *number;
  }
  if (const auto* integer = std::get_if<std::int64_t>(&found->second); integer != nullptr) {
    return static_cast<double>(*integer);
  }
  return std::nan("");
}

// The remembered radius of `filter_id`, NaN when none is stored.
double stored_radius(const QString& filter_id) {
  const auto stored = QJsonDocument::fromJson(patchy::ui::app_settings().value(kKey).toString().toUtf8()).object();
  const auto value =
      stored.value(filter_id).toObject().value(QStringLiteral("parameters")).toObject().value(QStringLiteral("radius"));
  return value.isDouble() ? value.toDouble() : std::nan("");
}

// The stored values are checked against the dialog's own controls, so a catalog change never
// breaks a saved entry: unknown keys dropped, a wrong type or unknown option keeps the default,
// numbers clamped (integers rounded), another schema version ignored, today's colors kept.
void ui_filter_dialog_remembered_settings_follow_the_dialog_controls() {
  patchy::FilterRegistry registry;
  patchy::register_builtin_filters(registry);
  const auto* blur = registry.find("patchy.filters.gaussian_blur");
  const auto* noise = registry.find("patchy.filters.add_noise");
  CHECK(blur != nullptr && noise != nullptr);
  if (blur == nullptr || noise == nullptr) {
    return;
  }
  const auto blur_spec = patchy::ui::filter_dialog_spec_for(*blur);
  const patchy::RgbColor foreground{10, 20, 30};
  const patchy::RgbColor background{40, 50, 60};
  const auto blur_base = registry.default_invocation(blur->identifier, foreground, background);
  CHECK(blur_spec.controls.size() == 1U && blur_spec.controls.front().typed_maximum.has_value());
  const auto maximum = blur_spec.controls.front().typed_maximum.value_or(0.0);

  const auto entry = [](const QJsonObject& parameters, int schema = 1) {
    QJsonObject object;
    object.insert(QStringLiteral("schema"), schema);
    object.insert(QStringLiteral("parameters"), parameters);
    return object;
  };
  auto clamped = patchy::ui::apply_remembered_filter_parameters(
      blur_spec, blur_base, entry({{QStringLiteral("radius"), 99999.0}, {QStringLiteral("unknown"), 3.0}}));
  CHECK(std::abs(number_at(clamped, "radius") - maximum) < 1e-9);
  CHECK(!clamped.parameters.contains("unknown"));
  CHECK(clamped.foreground.red == 10 && clamped.background.blue == 60);
  const auto wrong_type =
      patchy::ui::apply_remembered_filter_parameters(blur_spec, blur_base, entry({{QStringLiteral("radius"), QStringLiteral("big")}}));
  CHECK(std::abs(number_at(wrong_type, "radius") - 2.0) < 1e-9);
  const auto other_schema =
      patchy::ui::apply_remembered_filter_parameters(blur_spec, blur_base, entry({{QStringLiteral("radius"), 9.0}}, 2));
  CHECK(std::abs(number_at(other_schema, "radius") - 2.0) < 1e-9);

  const auto noise_spec = patchy::ui::filter_dialog_spec_for(*noise);
  const auto noise_base = registry.default_invocation(noise->identifier, foreground, background);
  const auto mixed = patchy::ui::apply_remembered_filter_parameters(
      noise_spec, noise_base,
      entry({{QStringLiteral("distribution"), QStringLiteral("bogus")},
             {QStringLiteral("monochromatic"), true},
             {QStringLiteral("seed"), 5.6}}));
  CHECK(std::get<std::string>(mixed.parameters.at("distribution")) == "uniform");
  CHECK(std::get<bool>(mixed.parameters.at("monochromatic")));
  CHECK(std::get<std::int64_t>(mixed.parameters.at("seed")) == 6);
  CHECK(registry.normalize(mixed).has_value());

  // A round trip through the settings, and a damaged value that reads as nothing stored.
  patchy::ui::app_settings().remove(kKey);
  const auto clear = qScopeGuard([] { patchy::ui::app_settings().remove(kKey); });
  auto applied = blur_base;
  applied.parameters["radius"] = 6.5;
  patchy::ui::remember_filter_settings(blur_spec, applied);
  CHECK(std::abs(number_at(patchy::ui::remembered_filter_settings(blur_spec, blur_base), "radius") - 6.5) < 1e-9);
  patchy::ui::app_settings().setValue(kKey, QStringLiteral("{not json"));
  CHECK(std::abs(number_at(patchy::ui::remembered_filter_settings(blur_spec, blur_base), "radius") - 2.0) < 1e-9);
}

QDialogButtonBox* dialog_buttons(QDialog& dialog) { return dialog.findChild<QDialogButtonBox*>(); }

// Opens Gaussian Blur from the menu and hands its Radius spin box to `drive`.
void drive_gaussian_blur(patchy::ui::MainWindow& window, const std::function<void(QDialog&, QDoubleSpinBox&)>& drive) {
  bool driven = false;
  when_dialog_visible(QStringLiteral("patchyFilterDialog"), [&](QDialog& dialog) {
    auto* radius = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("filterRadiusSpin"));
    CHECK(radius != nullptr);
    if (radius != nullptr) {
      drive(dialog, *radius);
    } else {
      dialog.reject();
    }
    driven = true;
  });
  require_action(window, "filterAction_patchy_filters_gaussian_blur")->trigger();
  CHECK(process_events_until([&] { return driven; }, 15000));
}

std::unique_ptr<patchy::ui::MainWindow> small_document_window() {
  constexpr int kWidth = 120;
  constexpr int kHeight = 90;
  const auto format = patchy::PixelFormat::rgba8();
  patchy::Document built(kWidth, kHeight, format);
  auto& layer = built.add_pixel_layer("Paint", solid_pixels(kWidth, kHeight, format, QColor(60, 120, 220)));
  built.set_active_layer(layer.id());
  auto window = std::make_unique<patchy::ui::MainWindow>();
  window->add_document_session(std::move(built), QStringLiteral("Remembered"));
  show_window(*window);
  return window;
}

void ui_filter_dialog_opens_with_last_applied_settings() {
  patchy::ui::app_settings().remove(kKey);
  const auto clear = qScopeGuard([] { patchy::ui::app_settings().remove(kKey); });
  const auto gaussian = QStringLiteral("patchy.filters.gaussian_blur");
  {
    auto window = small_document_window();
    // Never applied: the catalog default.
    drive_gaussian_blur(*window, [](QDialog& dialog, QDoubleSpinBox& radius) {
      CHECK(std::abs(radius.value() - 2.0) < 1e-9);
      radius.setValue(7.5);
      dialog.accept();
    });
    CHECK(std::abs(stored_radius(gaussian) - 7.5) < 1e-9);
    // Reopened: the applied value. A change that is cancelled is not kept.
    drive_gaussian_blur(*window, [](QDialog& dialog, QDoubleSpinBox& radius) {
      CHECK(std::abs(radius.value() - 7.5) < 1e-9);
      radius.setValue(4.0);
      dialog.reject();
    });
    CHECK(std::abs(stored_radius(gaussian) - 7.5) < 1e-9);
    // Reset goes to the catalog default, not to what was remembered.
    drive_gaussian_blur(*window, [](QDialog& dialog, QDoubleSpinBox& radius) {
      CHECK(std::abs(radius.value() - 7.5) < 1e-9);
      auto* buttons = dialog_buttons(dialog);
      auto* reset = buttons != nullptr ? buttons->button(QDialogButtonBox::Reset) : nullptr;
      CHECK(reset != nullptr);
      if (reset != nullptr) {
        reset->click();
      }
      CHECK(std::abs(radius.value() - 2.0) < 1e-9);
      dialog.reject();
    });
    CHECK(std::abs(stored_radius(gaussian) - 7.5) < 1e-9);
  }
  // A new window after the settings were written out: the value comes from the store.
  patchy::ui::app_settings().sync();
  auto window = small_document_window();
  drive_gaussian_blur(*window, [](QDialog& dialog, QDoubleSpinBox& radius) {
    CHECK(std::abs(radius.value() - 7.5) < 1e-9);
    save_widget_artifact("ui_filter_dialog_opens_with_last_applied_settings", dialog);
    dialog.reject();
  });
}

// A new Smart Filter opens with what its dialog last applied; an edit of an existing entry
// opens with the entry's own values and is not remembered.
void ui_smart_filter_dialog_remembers_new_entries_not_edits() {
  SettingsValueRestorer notes_setting(QStringLiteral("imports/showPsdWarningsAndInfo"));
  patchy::ui::app_settings().remove(QStringLiteral("imports/showPsdWarningsAndInfo"));
  patchy::ui::app_settings().remove(kKey);
  const auto clear = qScopeGuard([] { patchy::ui::app_settings().remove(kKey); });
  const auto high_pass = QStringLiteral("patchy.smart_filters.high_pass");
  patchy::ui::MainWindow window;
  show_window(window);
  const auto layer_id = open_smart_object_fixture(window);
  auto& document = MainWindowTestAccess::document(window);

  const auto drive_high_pass = [&](const std::function<void(QDialog&, QDoubleSpinBox&)>& drive,
                                   const std::function<void()>& open) {
    bool driven = false;
    when_dialog_visible(QStringLiteral("patchyFilterDialog"), [&](QDialog& dialog) {
      auto* radius = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("filterRadiusSpin"));
      CHECK(radius != nullptr);
      if (radius != nullptr) {
        drive(dialog, *radius);
      } else {
        dialog.reject();
      }
      driven = true;
    });
    open();
    CHECK(process_events_until([&] { return driven; }, 15000));
  };
  const auto add = [&] { require_action(window, "filterAction_patchy_filters_high_pass")->trigger(); };
  const auto edit_first = [&] {
    auto* list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
    CHECK(list != nullptr);
    if (list == nullptr) {
      return;
    }
    auto* row = list->itemWidget(require_layer_item(*list, QStringLiteral("small")));
    auto* edit = row != nullptr ? row->findChild<QToolButton*>(QStringLiteral("layerSmartFilterEditButton")) : nullptr;
    CHECK(edit != nullptr && edit->isEnabled());
    if (edit != nullptr) {
      edit->click();
    }
  };
  const auto entry_radius = [&] {
    const auto* layer = std::as_const(document).find_layer(layer_id);
    const auto* stack = layer != nullptr ? layer->smart_filter_stack() : nullptr;
    if (stack == nullptr || stack->entries.empty()) {
      return std::nan("");
    }
    const auto* filter = std::get_if<patchy::HighPassSmartFilter>(&stack->entries.front().parameters);
    return filter != nullptr ? filter->radius_pixels : std::nan("");
  };

  drive_high_pass(
      [](QDialog& dialog, QDoubleSpinBox& radius) {
        CHECK(std::abs(radius.value() - 10.0) < 1e-9);
        radius.setValue(4.25);
        dialog.accept();
      },
      add);
  CHECK(std::abs(entry_radius() - 4.25) < 1e-9);
  CHECK(std::abs(stored_radius(high_pass) - 4.25) < 1e-9);

  // As if another High Pass was added elsewhere since: the store says 7.
  QJsonObject parameters;
  parameters.insert(QStringLiteral("radius"), 7.0);
  QJsonObject entry;
  entry.insert(QStringLiteral("schema"), 1);
  entry.insert(QStringLiteral("parameters"), parameters);
  QJsonObject all;
  all.insert(high_pass, entry);
  patchy::ui::app_settings().setValue(kKey, QString::fromUtf8(QJsonDocument(all).toJson(QJsonDocument::Compact)));

  drive_high_pass(
      [](QDialog& dialog, QDoubleSpinBox& radius) {
        CHECK(std::abs(radius.value() - 4.25) < 1e-9);
        radius.setValue(9.75);
        dialog.accept();
      },
      edit_first);
  CHECK(std::abs(entry_radius() - 9.75) < 1e-9);
  CHECK(std::abs(stored_radius(high_pass) - 7.0) < 1e-9);

  drive_high_pass(
      [](QDialog& dialog, QDoubleSpinBox& radius) {
        CHECK(std::abs(radius.value() - 7.0) < 1e-9);
        dialog.reject();
      },
      add);
}

// A detailed 8-bit pattern, so a blur or twirl changes nearly every pixel.
patchy::PixelBuffer detailed_pixels(int width, int height) {
  patchy::PixelBuffer pixels(width, height, patchy::PixelFormat::rgba8());
  for (int y = 0; y < height; ++y) {
    for (int x = 0; x < width; ++x) {
      auto* pixel = pixels.pixel(x, y);
      const auto stripe = ((x / 6) + (y / 9)) % 2 == 0;
      pixel[0] = static_cast<std::uint8_t>(stripe ? 230 : 30);
      pixel[1] = static_cast<std::uint8_t>((x * 255) / std::max(1, width - 1));
      pixel[2] = static_cast<std::uint8_t>(((x ^ y) * 7) & 0xff);
      pixel[3] = 255;
    }
  }
  return pixels;
}

// Opens `identifier`'s dialog on a 1600 x 1200 layer, zooms its preview to 100%, pans, and
// checks the full-size detail the preview shows against the pixels Apply writes there.
void check_dialog_preview_at_100_percent_matches_apply(const QString& identifier, const char* action,
                                                       const std::function<void(QDialog&)>& set_values,
                                                       const std::string& artifact) {
  constexpr int kWidth = 1600;
  constexpr int kHeight = 1200;
  patchy::Document built(kWidth, kHeight, patchy::PixelFormat::rgba8());
  auto& layer = built.add_pixel_layer("Pattern", detailed_pixels(kWidth, kHeight));
  const auto layer_id = layer.id();
  built.set_active_layer(layer_id);
  patchy::ui::MainWindow window;
  window.add_document_session(std::move(built), QStringLiteral("Large"));
  show_window(window);

  QImage detail;
  QRect detail_rect;
  bool driven = false;
  when_dialog_visible(QStringLiteral("patchyFilterDialog"), [&](QDialog& dialog) {
    driven = true;
    set_values(dialog);
    auto* preview =
        static_cast<patchy::ui::ZoomableImagePreview*>(dialog.findChild<QWidget*>(QStringLiteral("filterDialogPreview")));
    auto* zoom_100 = dialog.findChild<QPushButton*>(QStringLiteral("filterDialogZoom100"));
    CHECK(preview != nullptr && zoom_100 != nullptr);
    if (preview == nullptr || zoom_100 == nullptr) {
      dialog.reject();
      return;
    }
    CHECK(process_events_until(
        [&] { return preview->property("filterDialogRenderedFilterId").toString() == identifier; }, 15000));
    // Fit shows the whole full-size frame reduced: the readout is the canvas's, far below 100%.
    CHECK(preview->fit_mode());
    CHECK(preview->property("previewZoomPercent").toInt() < 50);
    CHECK(preview->detail_image().isNull());
    zoom_100->click();
    CHECK(preview->property("previewZoomPercent").toInt() == 100);
    CHECK(process_events_until([&] { return preview->property("filterDialogDetailReady").toBool(); }, 30000));
    const auto first_rect = preview->property("filterDialogDetailRect").toRect();
    CHECK(!first_rect.isEmpty());
    // A pan past the rendered margin brings in a new area at full size. Pressed away from
    // the middle, where a centered filter's overlay handle sits.
    const auto center = preview->rect().center() - QPoint(120, 60);
    send_mouse(*preview, QEvent::MouseButtonPress, center, Qt::LeftButton, Qt::LeftButton);
    send_mouse(*preview, QEvent::MouseMove, center + QPoint(300, 150), Qt::NoButton, Qt::LeftButton);
    send_mouse(*preview, QEvent::MouseButtonRelease, center + QPoint(300, 150), Qt::LeftButton, Qt::NoButton);
    CHECK(process_events_until(
        [&] {
          return preview->property("filterDialogDetailReady").toBool() &&
                 preview->property("filterDialogDetailRect").toRect() != first_rect;
        },
        30000));
    detail = preview->detail_image();
    detail_rect = preview->property("filterDialogDetailRect").toRect();
    // The detail covers what the preview shows.
    const auto visible = preview->visible_logical_rect();
    const auto drawn = preview->detail_rect();
    CHECK(drawn.contains(visible.adjusted(1.0, 1.0, -1.0, -1.0)));
    save_widget_artifact(artifact, dialog);
    dialog.accept();
  });
  require_action(window, action)->trigger();
  CHECK(process_events_until([&] { return driven; }, 15000));
  CHECK(!detail.isNull() && detail.size() == detail_rect.size());
  const auto* applied = std::as_const(MainWindowTestAccess::document(window)).find_layer(layer_id);
  CHECK(applied != nullptr);
  if (applied == nullptr || detail.isNull() || detail.size() != detail_rect.size()) {
    return;
  }
  const auto& pixels = applied->pixels();
  const auto bounds = applied->bounds();
  const auto image = detail.convertToFormat(QImage::Format_RGBA8888);
  int mismatches = 0;
  int largest_difference = 0;
  for (int y = 0; y < detail_rect.height(); ++y) {
    const auto* shown = image.constScanLine(y);
    for (int x = 0; x < detail_rect.width(); ++x) {
      const auto doc_x = detail_rect.x() + x;
      const auto doc_y = detail_rect.y() + y;
      const auto inside = doc_x >= bounds.x && doc_y >= bounds.y && doc_x < bounds.x + pixels.width() &&
                          doc_y < bounds.y + pixels.height();
      std::uint8_t expected[4] = {0, 0, 0, 0};
      if (inside) {
        const auto* source = pixels.pixel(doc_x - bounds.x, doc_y - bounds.y);
        for (int channel = 0; channel < 4; ++channel) {
          expected[channel] = source[channel];
        }
      }
      const auto* actual = shown + static_cast<std::ptrdiff_t>(x) * 4;
      const auto same = expected[3] == 0 ? actual[3] == 0
                                         : actual[0] == expected[0] && actual[1] == expected[1] &&
                                               actual[2] == expected[2] && actual[3] == expected[3];
      if (!same) {
        ++mismatches;
        for (int channel = 0; channel < 4; ++channel) {
          largest_difference = std::max(largest_difference, std::abs(actual[channel] - expected[channel]));
        }
      }
    }
  }
  if (mismatches != 0) {
    std::cout << "  [detail] " << mismatches << " of " << detail_rect.width() * detail_rect.height()
              << " pixels differ, by up to " << largest_difference << '\n';
  }
  CHECK(mismatches == 0);
  // The applied pixels of the same area, for the review shots.
  save_image_artifact(artifact + "_applied", QImage(reinterpret_cast<const uchar*>(pixels.pixel(0, 0)), pixels.width(),
                                                    pixels.height(), static_cast<qsizetype>(pixels.width()) * 4,
                                                    QImage::Format_RGBA8888)
                                                 .copy(detail_rect.translated(-bounds.x, -bounds.y)));
}

// Gaussian Blur has a finite reach: the visible area renders from a window of the layer.
void ui_filter_dialog_preview_at_100_percent_matches_applied_gaussian_blur() {
  check_dialog_preview_at_100_percent_matches_apply(
      QStringLiteral("patchy.filters.gaussian_blur"), "filterAction_patchy_filters_gaussian_blur",
      [](QDialog& dialog) {
        auto* radius = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("filterRadiusSpin"));
        CHECK(radius != nullptr);
        if (radius != nullptr) {
          radius->setValue(10.0);
        }
      },
      "ui_filter_dialog_preview_at_100_percent_gaussian_blur");
}

// Twirl reads the whole layer: the full-size render is kept and each pan crops from it.
void ui_filter_dialog_preview_at_100_percent_matches_applied_twirl() {
  check_dialog_preview_at_100_percent_matches_apply(
      QStringLiteral("patchy.filters.twirl"), "filterAction_patchy_filters_twirl", [](QDialog&) {},
      "ui_filter_dialog_preview_at_100_percent_twirl");
}

}  // namespace

std::vector<patchy::test::TestCase> filter_dialog_memory_tests() {
  return {
      {"ui_filter_dialog_remembered_settings_follow_the_dialog_controls",
       ui_filter_dialog_remembered_settings_follow_the_dialog_controls},
      {"ui_filter_dialog_opens_with_last_applied_settings", ui_filter_dialog_opens_with_last_applied_settings},
      {"ui_smart_filter_dialog_remembers_new_entries_not_edits", ui_smart_filter_dialog_remembers_new_entries_not_edits},
      {"ui_filter_dialog_preview_at_100_percent_matches_applied_gaussian_blur",
       ui_filter_dialog_preview_at_100_percent_matches_applied_gaussian_blur},
      {"ui_filter_dialog_preview_at_100_percent_matches_applied_twirl",
       ui_filter_dialog_preview_at_100_percent_matches_applied_twirl},
  };
}
