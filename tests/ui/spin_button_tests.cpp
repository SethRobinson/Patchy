// The - and + of number fields, clicked for real in Windows 11's style (docs/ui-conventions-dialogs.md):
// each window here once built its fields without the shared button style, which left dots for
// buttons and a raise button under the text box. Every window is checked and captured in Dark and
// Light (test-artifacts/spin_buttons_<window>_<scheme>.png). Scan a Book to PDF, which needs a
// scanned book, is in book_scan_tilt_typing_tests.cpp.
#include "core/document.hpp"
#include "core/document_depth.hpp"
#include "image_tools_test_support.hpp"
#include "scripting_test_support.hpp"
#include "spin_button_checks.hpp"
#include "test_harness.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/color_dock_panel.hpp"
#include "ui/filter_workflows.hpp"
#include "ui/gemini_images.hpp"
#include "ui/hdr_color_controls.hpp"
#include "ui/main_window.hpp"
#include "ui/openai_images.hpp"
#include "ui/openai_images_dialog.hpp"
#include "ui/painted_pixel_outline.hpp"
#include "ui/shape_appearance_dialog.hpp"
#include "ui/stroke_preset_manager_dialog.hpp"
#include "ui/tool_palette_footer.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QDoubleSpinBox>
#include <QFrame>
#include <QPushButton>
#include <QScopeGuard>
#include <QSpinBox>
#include <QTabWidget>

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace {

using namespace patchy::test::ui;
using patchy::ui::ColorSchemePreference;
using patchy::ui::MainWindowTestAccess;

// Runs `body` with a scheme's name in Dark and then Light, in the Windows 11 style, and fails
// when it found anything.
void in_windows_style(const std::function<QStringList(const std::string& scheme)>& body) {
  const WindowsStyleScope style;
  ColorSchemeRestorer restore_scheme;
  QStringList problems;
  for (const auto preference : {ColorSchemePreference::Dark, ColorSchemePreference::Light}) {
    ColorSchemeRestorer::apply(preference);
    const std::string scheme = preference == ColorSchemePreference::Light ? "light" : "dark";
    for (const QString& problem : body(scheme)) {
      problems << QString::fromStdString(scheme) + QStringLiteral(" / ") + problem;
    }
  }
  print_spin_button_problems(problems);
  CHECK(problems.isEmpty());
}

template <typename Spin>
QStringList click_problems(QWidget& window, const char* name, double tolerance = 1e-9) {
  const QString object_name = QString::fromLatin1(name);
  return spin_button_click_problems(window, window.findChild<Spin*>(object_name), object_name, tolerance);
}

void ui_exposure_spin_buttons_work() {
  in_windows_style([](const std::string& scheme) {
    QStringList problems;
    const auto parent = make_themed_dialog_parent();
    when_dialog_visible(QStringLiteral("patchyExposureDialog"), [&](QDialog& dialog) {
      save_widget_artifact("spin_buttons_exposure_" + scheme, dialog);
      for (const char* name : {"exposureValueSpin", "exposureOffsetSpin", "exposureGammaSpin"}) {
        problems += click_problems<QDoubleSpinBox>(dialog, name);
      }
      dialog.reject();
    });
    (void)patchy::ui::request_exposure_settings(parent.get());
    return problems;
  });
}

void ui_painted_pixel_outline_options_spin_buttons_work() {
  in_windows_style([](const std::string& scheme) {
    QStringList problems;
    const auto parent = make_themed_dialog_parent();
    when_dialog_visible(QStringLiteral("paintedPixelOutlineOptionsDialog"), [&](QDialog& dialog) {
      save_widget_artifact("spin_buttons_painted_pixel_outline_" + scheme, dialog);
      problems += click_problems<QSpinBox>(dialog, "paintedPixelOutlineWidthSpin");
      dialog.reject();
    });
    (void)patchy::ui::request_painted_pixel_outline_options(parent.get(), {});
    return problems;
  });
}

void ui_stroke_presets_spin_buttons_work() {
  SettingsValueRestorer saved_presets{QString::fromLatin1(patchy::ui::kStrokeStylePresetsKey)};
  const QString name = QStringLiteral("Wide dashes");
  patchy::ui::save_stroke_style_presets(
      {patchy::ui::StrokeStylePreset{name, patchy::VectorStrokeAlignment::Center, patchy::VectorStrokeCap::Round,
                                     patchy::VectorStrokeJoin::Round, std::vector<double>{4.0, 2.0}, 1.0}});
  in_windows_style([&](const std::string& scheme) {
    QStringList problems;
    const auto parent = make_themed_dialog_parent();
    when_dialog_visible(QStringLiteral("strokePresetManagerDialog"), [&](QDialog& dialog) {
      save_widget_artifact("spin_buttons_stroke_presets_" + scheme, dialog);
      problems += click_problems<QDoubleSpinBox>(dialog, "strokePresetManagerOffsetSpin");
      dialog.reject();
    });
    (void)patchy::ui::request_stroke_preset_manager(parent.get(), name);
    return problems;
  });
}

// Expand and Animate, in the OpenAI and the Gemini window.
void ui_image_tools_spin_buttons_work() {
  using patchy::test::image_tools::MemoryKeyStore;
  using Dialog = patchy::ui::OpenAiImagesDialog;
  const EnvironmentVariableRestorer restore_openai_key("OPENAI_API_KEY");
  const EnvironmentVariableRestorer restore_gemini_key("GEMINI_API_KEY");
  qunsetenv("OPENAI_API_KEY");
  qunsetenv("GEMINI_API_KEY");
  SettingsGroupRestorer openai_settings(QStringLiteral("openAiImages"));
  SettingsGroupRestorer gemini_settings(QStringLiteral("geminiImages"));
  auto no_key = std::make_shared<QString>();
  const auto store = [no_key] { return std::make_unique<MemoryKeyStore>(no_key); };
  patchy::ui::openai::set_key_store_factory_for_testing(store);
  patchy::ui::gemini::set_key_store_factory_for_testing(store);
  const auto restore_stores = qScopeGuard([] {
    patchy::ui::openai::set_key_store_factory_for_testing(nullptr);
    patchy::ui::gemini::set_key_store_factory_for_testing(nullptr);
  });
  in_windows_style([](const std::string& scheme) {
    QStringList problems;
    patchy::ui::MainWindow window;
    show_window(window);
    MainWindowTestAccess::create_document(window, 640, 480);
    QApplication::processEvents();
    for (const std::string service : {"openAi", "gemini"}) {
      const std::string prefix = service + "Images";
      when_dialog_visible(QString::fromStdString(prefix + "Dialog"), [&](QDialog& shown) {
        auto* dialog = qobject_cast<Dialog*>(&shown);
        auto* tabs = shown.findChild<QTabWidget*>(QString::fromStdString(prefix + "ModeTabs"));
        CHECK(dialog != nullptr && tabs != nullptr);
        const auto check_tab = [&](Dialog::Tab tab, const std::string& label, const std::vector<std::string>& fields) {
          tabs->setCurrentIndex(dialog->tab_index(tab));
          process_events_for(30);
          save_widget_artifact("spin_buttons_" + service + "_" + label + "_" + scheme, shown);
          for (const std::string& field : fields) {
            problems += click_problems<QSpinBox>(shown, (prefix + field).c_str());
          }
        };
        check_tab(Dialog::ExpandTab, "expand", {"ExpandLeft", "ExpandRight", "ExpandTop", "ExpandBottom"});
        check_tab(Dialog::AnimateTab, "animate", {"AnimateFramesSpin", "AnimateDelaySpin"});
        shown.reject();
      });
      require_action(window, service == "gemini" ? "pluginsGeminiImagesAction" : "pluginsOpenAiImagesAction")->trigger();
      QApplication::processEvents();
    }
    return problems;
  });
}

// The 32-bit controls in each place that holds them: the Foreground Color window, the Color
// panel and the gradient stops window.
void ui_hdr_color_spin_buttons_work() {
  patchy::set_deep_editing_override(true);
  const auto restore = qScopeGuard([] { patchy::set_deep_editing_override(std::nullopt); });
  SettingsGroupRestorer panel_settings(QStringLiteral("colorPanel"));
  SettingsGroupRestorer tool_settings(QStringLiteral("tools"));
  in_windows_style([](const std::string& scheme) {
    QStringList problems;
    patchy::ui::MainWindow window;
    show_window(window);
    window.resize(1400, 900);
    CHECK(scripting_support::run_script(
        window, QStringLiteral("var doc = app.newDocument(240, 120); doc.convertBitDepth(32);")));
    MainWindowTestAccess::show_panel(window, QStringLiteral("colorDock"));
    process_events_for(20);
    auto* panel = window.findChild<patchy::ui::ColorDockPanel*>(QStringLiteral("colorPanel"));
    CHECK(panel != nullptr && panel->hdr_controls()->isVisible());
    require_canvas(window)->set_primary_color(QColor(149, 33, 33));
    panel->hdr_controls()->intensity_spin()->setValue(1.75);
    QApplication::processEvents();
    save_widget_artifact("spin_buttons_color_panel_" + scheme, *panel);
    problems += spin_button_click_problems(window, panel->hdr_controls()->intensity_spin(),
                                           QStringLiteral("Color panel, Intensity"));

    panel->foreground_chip()->click();
    process_events_for(20);
    auto* color_window = window.findChild<QDialog*>(QStringLiteral("patchyColorDialog"));
    CHECK(color_window != nullptr && color_window->isVisible());
    auto* hdr = color_window->findChild<patchy::ui::HdrColorControls*>();
    CHECK(hdr != nullptr && hdr->isVisible());
    save_widget_artifact("spin_buttons_color_window_" + scheme, *color_window);
    problems += spin_button_click_problems(*color_window, hdr->intensity_spin(), QStringLiteral("window, Intensity"));
    for (int channel = 0; channel < 3; ++channel) {
      // A linear value is kept as an 8-bit color and stops, so it lands near the number asked for.
      problems += spin_button_click_problems(*color_window, hdr->linear_spin(channel),
                                             QStringLiteral("window, linear %1").arg(channel), 0.02);
    }
    color_window->close();

    require_action(window, "toolGradientAction")->trigger();
    QApplication::processEvents();
    when_dialog_visible(QStringLiteral("gradientStopsDialog"), [&](QDialog& dialog) {
      auto* controls = dialog.findChild<patchy::ui::HdrColorControls*>(QStringLiteral("gradientStopHdrControls"));
      CHECK(controls != nullptr && controls->isVisible());
      save_widget_artifact("spin_buttons_gradient_stops_" + scheme, dialog);
      problems += spin_button_click_problems(dialog, controls->intensity_spin(), QStringLiteral("gradient stop"));
      dialog.reject();
    });
    auto* edit_stops = window.findChild<QPushButton*>(QStringLiteral("gradientEditStopsButton"));
    CHECK(edit_stops != nullptr);
    edit_stops->click();
    QApplication::processEvents();
    return problems;
  });
}

// The Color panel's number boxes beside its horizontal sliders, in the three layouts that have them.
void ui_color_panel_slider_spin_buttons_work() {
  using Panel = patchy::ui::ColorDockPanel;
  using View = Panel::View;
  using Channel = Panel::Channel;
  struct Layout {
    View view;
    std::string name;
    std::vector<Channel> channels;
  };
  const std::vector<Layout> layouts = {
      {View::RgbSliders, "rgb", {Channel::Red, Channel::Green, Channel::Blue}},
      {View::HsbSliders, "hsv", {Channel::Hue, Channel::Saturation, Channel::Brightness}},
      {View::CmykSliders, "cmyk", {Channel::Cyan, Channel::Magenta, Channel::Yellow, Channel::Black}}};
  SettingsGroupRestorer panel_settings(QStringLiteral("colorPanel"));
  in_windows_style([&](const std::string& scheme) {
    QStringList problems;
    patchy::ui::MainWindow window;
    show_window(window);
    window.resize(1400, 900);
    MainWindowTestAccess::create_document(window, 240, 120);
    MainWindowTestAccess::show_panel(window, QStringLiteral("colorDock"));
    process_events_for(20);
    auto* panel = window.findChild<Panel*>(QStringLiteral("colorPanel"));
    CHECK(panel != nullptr && panel->isVisible());
    for (const auto& layout : layouts) {
      panel->set_view(layout.view);
      panel->set_channel(Channel::Red, 150);
      panel->set_channel(Channel::Green, 90);
      panel->set_channel(Channel::Blue, 60);
      process_events_for(20);
      save_widget_artifact("spin_buttons_color_panel_" + layout.name + "_" + scheme, *panel);
      for (const auto channel : layout.channels) {
        problems += spin_button_click_problems(window, panel->channel_spin(channel),
                                               panel->channel_spin(channel)->objectName());
      }
    }
    return problems;
  });
}

// Every number field the main window holds, in panels and bars that are hidden too. In the
// suite's own style: there a field without the shared buttons shows it by their size, seen or not.
void ui_main_window_number_fields_have_working_buttons() {
  patchy::ui::MainWindow window;
  show_window(window);
  MainWindowTestAccess::create_document(window, 240, 120);
  QApplication::processEvents();
  CHECK(window.findChildren<QAbstractSpinBox*>().size() > 40);
  const QStringList problems = spin_button_problems(window);
  print_spin_button_problems(problems);
  CHECK(problems.isEmpty());
}

// The opacity popup of a gradient stop on the canvas: it steps, stays open and stays on the screen.
void ui_gradient_opacity_popup_spin_buttons_work() {
  using Part = patchy::ui::CanvasWidget::GradientHandlePart;
  using Kind = patchy::ui::CanvasWidget::GradientHandlePartKind;
  SettingsGroupRestorer tool_settings(QStringLiteral("tools"));
  in_windows_style([](const std::string& scheme) {
    QStringList problems;
    patchy::ui::MainWindow window;
    show_window(window);
    MainWindowTestAccess::create_document(window, 400, 300);
    QApplication::processEvents();
    auto* canvas = require_canvas(window);
    require_action(window, "toolGradientAction")->trigger();
    QApplication::processEvents();
    auto* mode = window.findChild<QComboBox*>(QStringLiteral("gradientModeCombo"));
    CHECK(mode != nullptr);
    mode->setCurrentIndex(1);  // Fill Layer
    QApplication::processEvents();
    drag(*canvas, canvas->widget_position_for_document_point(QPoint(100, 150)),
         canvas->widget_position_for_document_point(QPoint(300, 150)));
    QApplication::processEvents();
    CHECK(canvas->gradient_fill_handles().has_value());
    CHECK(canvas->open_gradient_opacity_popup(Part{Kind::AlphaStop, 1}));
    process_events_for(20);
    auto* popup = canvas->gradient_opacity_popup();
    CHECK(popup != nullptr && popup->isVisible());
    auto* spin = popup->findChild<QSpinBox*>(QStringLiteral("gradientOpacityStopSpin"));
    CHECK(spin != nullptr);
    spin->setValue(40);
    process_events_until([&] { return canvas->render_settled(); }, 3000);
    save_window_popup_artifact("spin_buttons_gradient_opacity_" + scheme, window, *canvas, *popup);
    save_widget_artifact("spin_buttons_gradient_opacity_popup_" + scheme, *popup);
    problems += spin_button_click_problems(*popup, spin, QStringLiteral("gradientOpacityStopSpin"));
    // Still the same popup, whole on the screen, at the size its fields ask for.
    if (canvas->gradient_opacity_popup() != popup || !popup->isVisible()) {
      problems << QStringLiteral("a click on a button closed the popup");
    } else {
      if (!popup->screen()->availableGeometry().contains(popup->geometry())) {
        problems << QStringLiteral("the popup leaves the screen");
      }
      if (popup->width() < popup->sizeHint().width() || popup->height() < popup->sizeHint().height()) {
        problems << QStringLiteral("the popup is smaller than its fields need");
      }
      popup->close();
    }
    QApplication::processEvents();
    return problems;
  });
}

}  // namespace

std::vector<patchy::test::TestCase> spin_button_tests() {
  return {
      {"ui_exposure_spin_buttons_work", ui_exposure_spin_buttons_work},
      {"ui_painted_pixel_outline_options_spin_buttons_work", ui_painted_pixel_outline_options_spin_buttons_work},
      {"ui_stroke_presets_spin_buttons_work", ui_stroke_presets_spin_buttons_work},
      {"ui_image_tools_spin_buttons_work", ui_image_tools_spin_buttons_work},
      {"ui_hdr_color_spin_buttons_work", ui_hdr_color_spin_buttons_work},
      {"ui_color_panel_slider_spin_buttons_work", ui_color_panel_slider_spin_buttons_work},
      {"ui_main_window_number_fields_have_working_buttons", ui_main_window_number_fields_have_working_buttons},
      {"ui_gradient_opacity_popup_spin_buttons_work", ui_gradient_opacity_popup_spin_buttons_work},
  };
}
