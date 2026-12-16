#include "ui/canvas_widget.hpp"
#include "core/adjustment_layer.hpp"
#include "ui/style_browser.hpp"
#include "ui/color_panel.hpp"
#include "formats/bmp_document_io.hpp"
#include "formats/aseprite_document_io.hpp"
#include "formats/ico_document_io.hpp"
#include "formats/tga_document_io.hpp"
#include "ui/layer_list_widget.hpp"
#include "ui/layer_style_dialog.hpp"
#include "ui/main_window.hpp"
#include "ui/qt_paths.hpp"
#include "psd/psd_document_io.hpp"
#include "test_harness.hpp"
#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QDialog>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QComboBox>
#include <QGroupBox>
#include <QItemSelectionModel>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMetaObject>
#include <QMenu>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSpinBox>
#include <QStatusBar>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QWidget>
#include <algorithm>
#include <atomic>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cmath>
#include <numbers>
#include <chrono>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>
#include "local_psd_fixtures.hpp"
#include "photoshop_polygon_fixture.hpp"
#include "ui_test_access.hpp"
#include "ui_test_support.hpp"
#include "ui/appearance_properties.hpp"
#include "core/vector_live_shapes.hpp"
#include "core/vector_raster.hpp"
#include "ui/style_library.hpp"
#include "ui/pattern_library.hpp"

using namespace patchy;
using namespace patchy::ui;
using namespace patchy::test::ui;

namespace {

template<class Widget>
Widget* field(QWidget& parent, const char* name) {
  auto* result = parent.findChild<Widget*>(QLatin1String(name));
  CHECK(result != nullptr);
  return result;
}

QDialog* appearance_dialog(const char* name) {
  for (auto* widget : QApplication::topLevelWidgets())
    if (widget->objectName() == QLatin1String(name)) return qobject_cast<QDialog*>(widget);
  CHECK(false);
  return nullptr;
}

Layer rectangle(LayerId id, double left, double width, std::array<double, 4> radii, RgbColor color) {
  Layer layer(id, "Rectangle " + std::to_string(id), PixelBuffer());
  LiveShapeParams params;
  params.kind = std::any_of(radii.begin(), radii.end(), [](double value) { return value > 0; })
      ? LiveShapeKind::RoundedRectangle : LiveShapeKind::Rectangle;
  params.left = left; params.top = 20; params.right = left + width; params.bottom = 100;
  params.corner_radii = radii; params.index = static_cast<int>(id);
  populate_live_shape_box_corners(params);
  VectorShapeContent content;
  content.path.subpaths = generate_live_shape_subpaths(params);
  content.origination.push_back(params);
  content.fill.kind = VectorFillKind::Solid; content.fill.color = color;
  content.stroke.enabled = true; content.stroke.width = static_cast<double>(id);
  content.stroke.content.color = color;
  layer.set_vector_shape(std::move(content));
  layer.metadata()[kLayerMetadataVectorShape] = "1";
  update_vector_shape_raster(layer, Rect::from_size(600, 400), nullptr);
  return layer;
}

AppearanceDialogContext<ShapeAppearanceSettings> shape_context(const std::vector<Layer>& layers) {
  AppearanceDialogContext<ShapeAppearanceSettings> result;
  result.selected_count = layers.size();
  for (const auto& layer : layers) {
    result.originals.push_back(shape_appearance_settings(layer));
    result.names.push_back(QString::fromStdString(layer.name()));
  }
  return result;
}

void ui_batch_shape_fields_radii_and_full_apply() {
  const std::vector<Layer> layers{rectangle(1, 10, 130, {2, 4, 6, 8}, {210, 20, 30}),
                                 rectangle(2, 210, 30, {0, 0, 0, 0}, {10, 180, 40})};
  auto context = shape_context(layers);
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = appearance_dialog("shapeAppearanceDialog");
    CHECK(field<QLabel>(*dialog, "shapeAppearanceSelectionSummary")->text().contains("2"));
    auto* radius_link = field<QToolButton>(*dialog, "shapeGeometryRadiusLinkButton");
    CHECK(!radius_link->isChecked());
    CHECK(!field<QDoubleSpinBox>(*dialog, "shapeGeometryWidthSpin")->isEnabled());
    CHECK(field<QDoubleSpinBox>(*dialog, "shapeStrokeWidthSpin")->property("appearanceMixed").toBool());
    field<QDoubleSpinBox>(*dialog, "shapeGeometryRadiusTopLeftSpin")->setValue(90);
    field<QDoubleSpinBox>(*dialog, "shapeStrokeWidthSpin")->setValue(7);
    dialog->accept();
  }));
  const auto edited = request_shape_appearance_settings(nullptr, {}, context.originals.front(), {},
      nullptr, nullptr, nullptr, {}, {}, {}, &context);
  CHECK(edited.has_value());
  for (std::size_t i = 0; i < layers.size(); ++i) {
    const auto next = apply_shape_appearance_edits(context.originals[i], *edited);
    CHECK(next.stroke.width == 7);
    CHECK(next.fill == context.originals[i].fill);
    CHECK(next.stroke.content == context.originals[i].stroke.content);
    CHECK(next.geometry->corner_radii[0] == 90);
    CHECK(next.geometry->corner_radii[1] == context.originals[i].geometry->corner_radii[1]);
    CHECK(next.geometry->left == context.originals[i].geometry->left);
    CHECK(next.geometry->right == context.originals[i].geometry->right);
    const auto content = assemble_shape_appearance(*layers[i].vector_shape(), next);
    CHECK(content.path.bounds()->left == context.originals[i].geometry->left);
    CHECK(content.path.bounds()->right == context.originals[i].geometry->right);
    CHECK(content.origination.front().index == context.originals[i].geometry->index);
  }
  QTimer::singleShot(0, [&] {
    auto* dialog = appearance_dialog("shapeAppearanceDialog");
    field<QToolButton>(*dialog, "shapeGeometryRadiusLinkButton")->setChecked(true);
    field<QDoubleSpinBox>(*dialog, "shapeGeometryRadiusBottomLeftSpin")->setValue(15);
    field<QPushButton>(*dialog, "shapeAppearanceApplyAllButton")->click();
    field<QCheckBox>(*dialog, "shapeAppearancePreviewCheck")->setChecked(false);
    dialog->accept();
  });
  const auto all = request_shape_appearance_settings(nullptr, {}, context.originals.front(), {},
      nullptr, nullptr, nullptr, {}, {}, {}, &context);
  CHECK(all && all->preview_enabled);
  const auto second = apply_shape_appearance_edits(context.originals[1], *all);
  CHECK(second.fill == context.originals.front().fill);
  CHECK(second.geometry->left == 210 && second.geometry->right == 240);
  for (auto value : second.geometry->corner_radii) CHECK(value == 15);
}

void ui_batch_shape_same_value_and_nested_picker_cancel() {
  const std::vector<Layer> layers{rectangle(1, 10, 130, {}, {210, 20, 30}),
                                 rectangle(2, 210, 50, {}, {10, 180, 40})};
  auto context = shape_context(layers);
  ShapeAppearanceSettings preview;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = appearance_dialog("shapeAppearanceDialog");
    auto* width = field<QDoubleSpinBox>(*dialog, "shapeStrokeWidthSpin");
    auto* text = width->findChild<QLineEdit*>();
    CHECK(text);
    // An explicit commit of the displayed value applies it to the other shape.
    QMetaObject::invokeMethod(text, "textEdited", Qt::DirectConnection, Q_ARG(QString, text->text()));
    QMetaObject::invokeMethod(width, "editingFinished", Qt::DirectConnection);
    QTimer::singleShot(0, guarded([&] {
      auto* picker_dialog = appearance_dialog("patchyColorDialog");
      auto* picker = field<PatchyColorPicker>(*picker_dialog, "patchyAdvancedColorPicker");
      picker->setCurrentColor(QColor(30, 40, 230));
      CHECK(apply_shape_appearance_edits(context.originals[1], preview).fill.color.blue == 230);
      picker_dialog->reject();
    }));
    field<QPushButton>(*dialog, "shapeFillColorButton")->click();
    CHECK(apply_shape_appearance_edits(context.originals[1], preview).fill == context.originals[1].fill);
    dialog->accept();
  }));
  const auto edited = request_shape_appearance_settings(nullptr, [&](const auto& value) { preview = value; },
      context.originals.front(), {}, nullptr, nullptr, nullptr, {}, {}, {}, &context);
  CHECK(edited.has_value());
  CHECK(apply_shape_appearance_edits(context.originals[1], *edited).stroke.width == 1);
  CHECK(apply_shape_appearance_edits(context.originals[1], *edited).fill == context.originals[1].fill);
}

void select_style_page(QDialog& dialog, const QString& name) {
  auto* categories = field<QListWidget>(dialog, "layerStyleCategoryList");
  for (int row = 0; row < categories->count(); ++row) {
    if (categories->item(row)->text() == name) { categories->setCurrentRow(row); return; }
  }
  CHECK(false);
}

void ui_batch_style_occurrences_missing_and_navigation() {
  Layer first(1, "First", PixelBuffer()), second(2, "Second", PixelBuffer()), missing(3, "Missing", PixelBuffer());
  LayerDropShadow shadow; shadow.enabled = true; shadow.size = 4; shadow.distance = 3;
  first.layer_style().drop_shadows = {shadow};
  shadow.color = {120, 20, 50}; shadow.size = 19; shadow.distance = 32;
  second.layer_style().drop_shadows = {shadow, shadow};
  AppearanceDialogContext<LayerStyleSettings> context;
  context.originals = {layer_style_settings(first), layer_style_settings(second), layer_style_settings(missing)};
  context.names = {"First", "Second", "Missing"}; context.selected_count = 3;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = appearance_dialog("patchyLayerStyleDialog");
    select_style_page(*dialog, "Drop Shadow");
    CHECK(field<QSpinBox>(*dialog, "layerStyleDropShadowSizeSpin")->property("appearanceMixed").toBool());
    field<QSpinBox>(*dialog, "layerStyleDropShadowSizeSpin")->setValue(9);
    select_style_page(*dialog, "Stroke");
    select_style_page(*dialog, "Blending Options");
    dialog->accept();
  }));
  const auto edited = request_layer_style_settings(nullptr, first, {}, nullptr, nullptr, nullptr, {}, nullptr, {}, {}, &context);
  CHECK(edited.has_value());
  const auto next = apply_layer_style_edits(context.originals[1], *edited);
  CHECK(next.style.drop_shadows.size() == 2);
  CHECK(next.style.drop_shadows.front().size == 9);
  CHECK(next.style.drop_shadows.front().distance == 32);
  CHECK(next.style.drop_shadows.front().color == shadow.color);
  CHECK(next.style.drop_shadows.back().size == 19);
  CHECK(next.style.strokes.empty());
  CHECK(apply_layer_style_edits(context.originals[2], *edited).style.drop_shadows.empty());
  QTimer::singleShot(0, [&] {
    auto* dialog = appearance_dialog("patchyLayerStyleDialog");
    select_style_page(*dialog, "Drop Shadow");
    // Same-value explicit enablement creates the missing occurrence only.
    auto* check = field<QCheckBox>(*dialog, "layerStyleDropShadowCategoryCheck");
    check->setChecked(false); check->setChecked(true);
    dialog->accept();
  });
  const auto enabled = request_layer_style_settings(nullptr, first, {}, nullptr, nullptr, nullptr, {}, nullptr, {}, {}, &context);
  CHECK(enabled.has_value());
  CHECK(apply_layer_style_edits(context.originals[1], *enabled).style.drop_shadows.front().size == 19);
  CHECK(apply_layer_style_edits(context.originals[2], *enabled).style.drop_shadows.front().enabled);
  QTimer::singleShot(0, [&] {
    auto* dialog = appearance_dialog("patchyLayerStyleDialog");
    select_style_page(*dialog, "Stroke"); select_style_page(*dialog, "Bevel & Emboss");
    select_style_page(*dialog, "Drop Shadow"); dialog->accept();
  });
  const auto noop = request_layer_style_settings(nullptr, first, {}, nullptr, nullptr, nullptr, {}, nullptr, {}, {}, &context);
  CHECK(noop && noop->edits->operations.empty());
}

void ui_batch_style_gradient_placement_and_picker_checkpoint() {
  Layer first(1, "First", PixelBuffer()), second(2, "Second", PixelBuffer());
  LayerGradientFill effect; effect.enabled = true;
  effect.gradient.color_stops = {{0, {255, 0, 0}}, {1, {0, 0, 255}}};
  effect.gradient.alpha_stops = {{0, 1}, {1, 1}};
  first.layer_style().gradient_fills = {effect};
  effect.gradient.angle_degrees = 23; effect.gradient.scale = 2.0F;
  effect.gradient.offset_x_percent = 32; effect.gradient.color_stops.front().color = {10, 150, 30};
  second.layer_style().gradient_fills = {effect};
  AppearanceDialogContext<LayerStyleSettings> context;
  context.originals = {layer_style_settings(first), layer_style_settings(second)};
  context.names = {"First", "Second"}; context.selected_count = 2;
  QTimer::singleShot(0, [&] {
    auto* dialog = appearance_dialog("patchyLayerStyleDialog");
    select_style_page(*dialog, "Gradient Overlay");
    field<QSpinBox>(*dialog, "layerStyleGradientOpacitySpin")->setValue(70);
    QTimer::singleShot(0, [&] {
      auto* picker_dialog = appearance_dialog("patchyColorDialog");
      field<PatchyColorPicker>(*picker_dialog, "patchyAdvancedColorPicker")->setCurrentColor(QColor(1, 2, 3));
      picker_dialog->reject();
    });
    field<QPushButton>(*dialog, "layerStyleGradientStopSwatchButton")->click();
    dialog->accept();
  });
  const auto edited = request_layer_style_settings(nullptr, first, {}, nullptr, nullptr, nullptr, {}, nullptr, {}, {}, &context);
  CHECK(edited.has_value());
  const auto after = apply_layer_style_edits(context.originals[1], *edited);
  CHECK(after.style.gradient_fills.front().gradient == effect.gradient);
  CHECK(std::abs(after.style.gradient_fills.front().opacity - 0.7F) < 1e-6F);
  QTimer::singleShot(0, [&] {
    auto* dialog = appearance_dialog("patchyLayerStyleDialog");
    select_style_page(*dialog, "Gradient Overlay");
    QTimer::singleShot(0, [&] {
      auto* picker = appearance_dialog("patchyColorDialog");
      field<PatchyColorPicker>(*picker, "patchyAdvancedColorPicker")->setCurrentColor(QColor(7, 8, 9));
      picker->accept();
    });
    field<QPushButton>(*dialog, "layerStyleGradientStopSwatchButton")->click();
    dialog->accept();
  });
  const auto ramp = request_layer_style_settings(nullptr, first, {}, nullptr, nullptr, nullptr, {}, nullptr, {}, {}, &context);
  CHECK(ramp.has_value());
  const auto gradient = apply_layer_style_edits(context.originals[1], *ramp).style.gradient_fills.front().gradient;
  CHECK(gradient.color_stops.front().color == (RgbColor{7, 8, 9}));
  CHECK(gradient.angle_degrees == 23 && gradient.scale == 2.0F && gradient.offset_x_percent == 32);
  QTimer::singleShot(0, [&] {
    auto* dialog = appearance_dialog("patchyLayerStyleDialog");
    select_style_page(*dialog, "Gradient Overlay");
    QMetaObject::invokeMethod(field<QLineEdit>(*dialog, "layerStyleGradientStopHexEdit"),
        "editingFinished", Qt::DirectConnection);
    dialog->accept();
  });
  const auto focused = request_layer_style_settings(nullptr, first, {}, nullptr, nullptr, nullptr, {}, nullptr, {}, {}, &context);
  CHECK(focused && focused->edits->operations.empty());
  QTimer::singleShot(0, [&] {
    auto* dialog = appearance_dialog("patchyLayerStyleDialog");
    select_style_page(*dialog, "Gradient Overlay");
    auto* hex = field<QLineEdit>(*dialog, "layerStyleGradientStopHexEdit");
    QMetaObject::invokeMethod(hex, "textEdited", Qt::DirectConnection, Q_ARG(QString, hex->text()));
    QMetaObject::invokeMethod(hex, "editingFinished", Qt::DirectConnection);
    dialog->accept();
  });
  const auto same = request_layer_style_settings(nullptr, first, {}, nullptr, nullptr, nullptr, {}, nullptr, {}, {}, &context);
  CHECK(same.has_value());
  const auto same_gradient = apply_layer_style_edits(context.originals[1], *same).style.gradient_fills.front().gradient;
  CHECK(same_gradient.color_stops == std::as_const(first).layer_style().gradient_fills.front().gradient.color_stops);
  CHECK(same_gradient.angle_degrees == 23 && same_gradient.scale == 2.0F && same_gradient.offset_x_percent == 32);
}

void ui_batch_style_stack_order_full_apply_and_no_style() {
  MainWindow window; show_window(window);
  Layer first(1, "First", PixelBuffer()), second(2, "Second", PixelBuffer()), missing(3, "Missing", PixelBuffer());
  LayerDropShadow shadow; shadow.enabled = true; shadow.size = 4;
  first.layer_style().drop_shadows = {shadow};
  shadow.size = 8; first.layer_style().drop_shadows.push_back(shadow);
  shadow.size = 22; shadow.color = {90, 40, 10};
  second.layer_style().drop_shadows = {shadow};
  second.layer_style().blend_clipped_elements = false;
  second.set_opacity(0.6F);
  AppearanceDialogContext<LayerStyleSettings> context;
  context.originals = {layer_style_settings(first), layer_style_settings(second), layer_style_settings(missing)};
  context.names = {"First", "Second", "Missing"}; context.selected_count = 3;
  QTimer::singleShot(0, [&] {
    auto* dialog = appearance_dialog("patchyLayerStyleDialog");
    select_style_page(*dialog, "Drop Shadow");
    field<QPushButton>(*dialog, "layerStyleAddDropShadowInstanceButton")->click();
    QApplication::processEvents();
    field<QSpinBox>(*dialog, "layerStyleDropShadowSizeSpin")->setValue(13);
    select_style_page(*dialog, "Drop Shadow");
    field<QPushButton>(*dialog, "layerStyleRemoveSelectedInstanceButton")->click();
    QApplication::processEvents();
    save_widget_artifact("ui_batch_style_dialog", *dialog);
    dialog->accept();
  });
  const auto edited = request_layer_style_settings(&window, first, {}, nullptr, nullptr, nullptr, {}, nullptr, {}, {}, &context);
  CHECK(edited.has_value());
  const auto one = apply_layer_style_edits(context.originals[0], *edited);
  const auto two = apply_layer_style_edits(context.originals[1], *edited);
  const auto three = apply_layer_style_edits(context.originals[2], *edited);
  CHECK(one.style.drop_shadows.size() == 2 && one.style.drop_shadows[0].size == 13 && one.style.drop_shadows[1].size == 8);
  CHECK(two.style.drop_shadows.size() == 1 && two.style.drop_shadows[0].size == 13);
  CHECK(two.style.drop_shadows[0].color == shadow.color);
  CHECK(three.style.drop_shadows.size() == 1 && three.style.drop_shadows[0].size == 13);
  CHECK(two.opacity == 60 && !two.style.blend_clipped_elements);
  QTimer::singleShot(0, [&] {
    auto* dialog = appearance_dialog("patchyLayerStyleDialog");
    field<QPushButton>(*dialog, "layerStyleApplyAllButton")->click();
    dialog->accept();
  });
  const auto all = request_layer_style_settings(nullptr, first, {}, nullptr, nullptr, nullptr, {}, nullptr, {}, {}, &context);
  CHECK(all.has_value());
  CHECK(layer_style_settings_equal(apply_layer_style_edits(context.originals[1], *all), context.originals[0]));
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = appearance_dialog("patchyLayerStyleDialog");
    CHECK(QMetaObject::invokeMethod(field<QWidget>(*dialog, "layerStyleStylesBrowser"), "no_style_clicked", Qt::DirectConnection));
    dialog->accept();
  }));
  const auto none = request_layer_style_settings(nullptr, first, {}, nullptr, nullptr, nullptr, {}, nullptr, {}, {}, &context);
  CHECK(none.has_value());
  const auto cleared = apply_layer_style_edits(context.originals[1], *none);
  CHECK(cleared.style.drop_shadows.empty());
  CHECK(cleared.opacity == 60 && !cleared.style.blend_clipped_elements);
}

void ui_batch_shape_mixed_geometry_compound_and_reset() {
  MainWindow window; show_window(window);
  auto ellipse = rectangle(1, 10, 110, {}, {20, 70, 200});
  auto ellipse_content = *std::as_const(ellipse).vector_shape();
  ellipse_content.origination.front().kind = LiveShapeKind::Ellipse;
  ellipse_content.path.subpaths = generate_live_shape_subpaths(ellipse_content.origination.front());
  ellipse.set_vector_shape(ellipse_content);
  auto compound = rectangle(3, 230, 60, {}, {20, 40, 60});
  auto compound_content = *std::as_const(compound).vector_shape();
  VectorShapePart a; a.groups = {3}; a.fill = compound_content.fill; a.stroke = compound_content.stroke;
  auto b = a; b.fill.color = {160, 140, 110}; b.stroke.content.color = {110, 10, 10}; b.stroke.enabled = false;
  compound_content.parts = {a, b}; compound.set_vector_shape(compound_content);
  auto unsupported = rectangle(4, 330, 40, {}, {50, 70, 20});
  auto unsupported_content = *std::as_const(unsupported).vector_shape();
  unsupported_content.origination.front().raw_descriptor = {1, 2, 3};
  unsupported.set_vector_shape(unsupported_content);
  std::vector<Layer> layers{ellipse, rectangle(2, 150, 30, {2, 4, 6, 8}, {10, 180, 40}), compound, unsupported};
  auto context = shape_context(layers);
  ShapeAppearanceSettings preview;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = appearance_dialog("shapeAppearanceDialog");
    auto* radius = field<QDoubleSpinBox>(*dialog, "shapeGeometryRadiusTopLeftSpin");
    CHECK(radius->value() == 2);
    CHECK(!radius->property("appearanceMixed").toBool());
    field<QToolButton>(*dialog, "shapeGeometryRadiusLinkButton")->click();
    // A linked same-value commit sets all four corners, even if TL did not change.
    auto* edit = radius->findChild<QLineEdit*>();
    QMetaObject::invokeMethod(edit, "textEdited", Qt::DirectConnection, Q_ARG(QString, edit->text()));
    QMetaObject::invokeMethod(radius, "editingFinished", Qt::DirectConnection);
    field<QDoubleSpinBox>(*dialog, "shapeStrokeWidthSpin")->setValue(17);
    save_widget_artifact("ui_batch_shape_dialog", *dialog);
    dialog->accept();
  }));
  const auto edited = request_shape_appearance_settings(&window, {}, context.originals.front(), {},
      nullptr, nullptr, nullptr, {}, {}, {}, &context);
  CHECK(edited.has_value());
  const auto rect = apply_shape_appearance_edits(context.originals[1], *edited);
  for (const auto radius : rect.geometry->corner_radii) CHECK(radius == 2);
  const auto assembled = assemble_shape_appearance(compound_content, apply_shape_appearance_edits(context.originals[2], *edited));
  CHECK(assembled.parts[0].stroke.width == 17 && assembled.parts[1].stroke.width == 17);
  CHECK(assembled.parts[0].fill == a.fill && assembled.parts[1].fill == b.fill);
  // A width is also the stroke switch (issue 311): typing one turns the off part's stroke on.
  CHECK(assembled.parts[1].stroke.content == b.stroke.content && assembled.parts[1].stroke.enabled);
  CHECK(apply_shape_appearance_edits(context.originals[0], *edited).geometry == context.originals[0].geometry);
  CHECK(!apply_shape_appearance_edits(context.originals[3], *edited).geometry.has_value());
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = appearance_dialog("shapeAppearanceDialog");
    field<QCheckBox>(*dialog, "shapeAppearancePreviewCheck")->setChecked(false);
    field<QPushButton>(*dialog, "shapeAppearanceResetButton")->click();
    CHECK(!preview.preview_enabled);
    dialog->accept();
  }));
  const auto reset = request_shape_appearance_settings(nullptr, [&](const auto& value) { preview = value; },
      context.originals.front(), {}, nullptr, nullptr, nullptr, {}, {}, {}, &context);
  CHECK(reset.has_value());
  CHECK(apply_shape_appearance_edits(context.originals[1], *reset).geometry == context.originals[1].geometry);
  QTimer::singleShot(0, [&] {
    auto* dialog = appearance_dialog("shapeAppearanceDialog");
    field<QCheckBox>(*dialog, "shapeAppearancePreviewCheck")->setChecked(false);
    field<QPushButton>(*dialog, "shapeAppearanceApplyAllButton")->click();
    dialog->accept();
  });
  const auto all = request_shape_appearance_settings(nullptr, {}, context.originals.front(), {},
      nullptr, nullptr, nullptr, {}, {}, {}, &context);
  CHECK(all && all->preview_enabled);
  const auto replaced = assemble_shape_appearance(compound_content, apply_shape_appearance_edits(context.originals[2], *all));
  for (const auto& part : replaced.parts) {
    CHECK(part.fill == context.originals.front().fill);
    CHECK(part.stroke == context.originals.front().stroke);
  }
  CHECK(replaced.path == compound_content.path);
}

void select_batch_layers(MainWindow& window, const std::vector<LayerId>& ids) {
  MainWindowTestAccess::refresh_layer_ui(window);
  auto* list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(list);
  QListWidgetItem* current = nullptr;
  {
    const QSignalBlocker blocker(list);
    list->clearSelection();
    for (int row = 0; row < list->count(); ++row) {
      auto* item = list->item(row);
      const auto id = static_cast<LayerId>(item->data(kLayerIdRole).toULongLong());
      if (std::find(ids.begin(), ids.end(), id) != ids.end()) item->setSelected(true);
      if (id == ids.front()) current = item;
    }
    list->setCurrentItem(current, QItemSelectionModel::NoUpdate);
  }
  QMetaObject::invokeMethod(list, "itemSelectionChanged", Qt::DirectConnection);
}

void ui_batch_style_transaction_groups_and_row_selection() {
  MainWindow window; show_window(window);
  auto& doc = MainWindowTestAccess::document(window);
  const auto group_id = doc.allocate_layer_id(), child_id = doc.allocate_layer_id(), untouched_id = doc.allocate_layer_id();
  Layer group(group_id, "Folder", LayerKind::Group);
  auto child = rectangle(child_id, 10, 120, {}, {200, 40, 20});
  auto untouched = rectangle(untouched_id, 210, 90, {}, {20, 140, 200});
  LayerDropShadow shadow; shadow.enabled = true; shadow.size = 3;
  group.layer_style().drop_shadows = {shadow}; group.set_opacity(0.734F);
  shadow.size = 17; child.layer_style().drop_shadows = {shadow};
  shadow.size = 31; untouched.layer_style().drop_shadows = {shadow};
  group.children().push_back(std::move(child)); group.children().push_back(std::move(untouched));
  doc.add_layer(std::move(group));
  select_batch_layers(window, {group_id, child_id});
  auto* list = field<QListWidget>(window, "layerList");
  CHECK(list->selectedItems().size() == 2);
  const auto before = MainWindowTestAccess::active_session_undo_depth(window);
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = appearance_dialog("patchyLayerStyleDialog");
    select_style_page(*dialog, "Drop Shadow");
    field<QSpinBox>(*dialog, "layerStyleDropShadowSizeSpin")->setValue(9);
    CHECK(process_events_until([&] { return std::as_const(doc).find_layer(child_id)->layer_style().drop_shadows[0].size == 9; }));
    field<QCheckBox>(*dialog, "layerStylePreviewCheck")->setChecked(false);
    CHECK(process_events_until([&] { return std::as_const(doc).find_layer(child_id)->layer_style().drop_shadows[0].size == 17; }));
    dialog->accept();
  }));
  field<QAction>(window, "layerBlendingOptionsAction")->trigger();
  CHECK(std::as_const(doc).find_layer(group_id)->layer_style().drop_shadows[0].size == 9);
  CHECK(std::as_const(doc).find_layer(child_id)->layer_style().drop_shadows[0].size == 9);
  CHECK(std::as_const(doc).find_layer(untouched_id)->layer_style().drop_shadows[0].size == 31);
  CHECK(std::as_const(doc).find_layer(group_id)->opacity() == 0.734F);
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == before + 1);
  MainWindowTestAccess::undo(window);
  CHECK(std::as_const(doc).find_layer(group_id)->layer_style().drop_shadows[0].size == 3);
  CHECK(std::as_const(doc).find_layer(child_id)->layer_style().drop_shadows[0].size == 17);
  MainWindowTestAccess::redo(window);
  select_batch_layers(window, {group_id, child_id});
  const auto details = [&] { return field<QLabel>(*list->itemWidget(list->currentItem()), "layerRowDetails"); };
  auto* row = details();
  send_mouse(*row, QEvent::MouseButtonPress, row->rect().center(), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
  row = details();
  send_mouse(*row, QEvent::MouseButtonRelease, row->rect().center(), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = appearance_dialog("patchyLayerStyleDialog");
    CHECK(field<QLabel>(*dialog, "layerStyleSelectionSummary")->text().contains("2"));
    CHECK(list->selectedItems().size() == 2);
    dialog->accept();
  }));
  row = details(); send_double_click(*row, row->rect().center());
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == before + 1);
  CHECK(list->selectedItems().size() == 2);
  QTimer::singleShot(0, [&] {
    auto* dialog = appearance_dialog("patchyLayerStyleDialog");
    field<QSpinBox>(*dialog, "layerStyleOpacitySpin")->setValue(25);
    dialog->reject();
  });
  field<QAction>(window, "layerBlendingOptionsAction")->trigger();
  CHECK(std::as_const(doc).find_layer(group_id)->opacity() == 0.734F);
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == before + 1);
}

void ui_batch_shape_transaction_cancel_and_noop() {
  VectorSettingsGuard guard;
  MainWindow window; show_window(window);
  auto& doc = MainWindowTestAccess::document(window);
  const auto first = doc.allocate_layer_id(), second = doc.allocate_layer_id();
  doc.add_layer(rectangle(first, 10, 130, {1, 2, 3, 4}, {210, 20, 30}));
  doc.add_layer(rectangle(second, 210, 30, {}, {10, 180, 40}));
  select_batch_layers(window, {first, second});
  const auto before = MainWindowTestAccess::active_session_undo_depth(window);
  const auto original = *std::as_const(doc).find_layer(second)->vector_shape();
  QTimer::singleShot(0, [&] {
    auto* dialog = appearance_dialog("shapeAppearanceDialog");
    field<QDoubleSpinBox>(*dialog, "shapeStrokeWidthSpin")->setValue(23);
    field<QDoubleSpinBox>(*dialog, "shapeGeometryRadiusTopLeftSpin")->setValue(40);
    dialog->reject(); // The second raster batch may still be pending.
  });
  MainWindowTestAccess::edit_active_shape_appearance(window);
  CHECK(process_events_until([&] { return !require_canvas(window)->processing_operation_active(); }));
  CHECK(shape_vector_appearance_equal(*std::as_const(doc).find_layer(second)->vector_shape(), original));
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == before);
  QTimer::singleShot(0, [&] { appearance_dialog("shapeAppearanceDialog")->accept(); });
  MainWindowTestAccess::edit_active_shape_appearance(window);
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == before);
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = appearance_dialog("shapeAppearanceDialog");
    field<QDoubleSpinBox>(*dialog, "shapeStrokeWidthSpin")->setValue(8);
    field<QCheckBox>(*dialog, "shapeAppearancePreviewCheck")->setChecked(false);
    CHECK(shape_vector_appearance_equal(*std::as_const(doc).find_layer(second)->vector_shape(), original));
    dialog->accept();
  }));
  MainWindowTestAccess::edit_active_shape_appearance(window);
  CHECK(std::as_const(doc).find_layer(second)->vector_shape()->stroke.width == 8);
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == before + 1);
}

void ui_batch_style_pattern_collision_cancel_undo() {
  MainWindow window; show_window(window);
  auto& doc = MainWindowTestAccess::document(window);
  const auto first = doc.allocate_layer_id(), second = doc.allocate_layer_id();
  doc.add_layer(rectangle(first, 10, 130, {}, {210, 20, 30}));
  doc.add_layer(rectangle(second, 210, 30, {}, {10, 180, 40}));
  select_batch_layers(window, {first, second});
  PatternResource tile;
  tile.id = "55555555-1111-2222-3333-444444444444"; tile.name = "Batch Tile";
  tile.tile = solid_pixels(3, 3, PixelFormat::rgba8(), QColor(30, 180, 40));
  tile.provenance = PatternProvenance::Authored;
  auto embedded = tile; embedded.tile = solid_pixels(2, 2, PixelFormat::rgba8(), QColor(190, 20, 30));
  doc.metadata().patterns.adopt(embedded);
  LayerStyle recipe; LayerPatternOverlay overlay;
  overlay.enabled = true; overlay.pattern_id = tile.id; overlay.pattern_name = tile.name;
  recipe.pattern_overlays = {overlay};
  const auto preset = window.style_library().add_style("Batch collision", recipe, {}, std::span<const PatternResource>(&tile, 1));
  CHECK(!preset.isEmpty());
  std::string alias;
  const auto run = [&](bool accept) {
    QTimer::singleShot(0, guarded([&] {
      auto* dialog = appearance_dialog("patchyLayerStyleDialog");
      CHECK(QMetaObject::invokeMethod(field<QWidget>(*dialog, "layerStyleStylesBrowser"), "style_clicked",
                                      Qt::DirectConnection, Q_ARG(QString, preset)));
      const auto& previews = std::as_const(doc);
      CHECK(previews.metadata().patterns.patterns.size() == 2);
      alias = previews.find_layer(first)->layer_style().pattern_overlays.front().pattern_id;
      CHECK(alias != tile.id);
      CHECK(previews.find_layer(second)->layer_style().pattern_overlays.front().pattern_id == alias);
      field<QCheckBox>(*dialog, "layerStylePreviewCheck")->setChecked(false);
      CHECK(previews.metadata().patterns.patterns.size() == 1);
      if (accept) dialog->accept(); else dialog->reject();
    }));
    field<QAction>(window, "layerBlendingOptionsAction")->trigger();
  };
  const auto before = MainWindowTestAccess::active_session_undo_depth(window);
  run(false);
  CHECK(std::as_const(doc).metadata().patterns.patterns.size() == 1);
  CHECK(std::as_const(doc).find_layer(second)->layer_style().pattern_overlays.empty());
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == before);
  run(true);
  CHECK(std::as_const(doc).metadata().patterns.patterns.size() == 2);
  CHECK(std::as_const(doc).metadata().patterns.find(alias)->tile.pixel(0, 0)[1] == 180);
  CHECK(std::as_const(doc).metadata().patterns.find(tile.id)->tile.pixel(0, 0)[0] == 190);
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == before + 1);
  ensure_artifact_dir();
  patchy::psd::DocumentIo::write_layered_rgb8_file(doc, std::filesystem::path("test-artifacts") / "batch-pattern-styles.psd");
  MainWindowTestAccess::undo(window);
  CHECK(std::as_const(doc).metadata().patterns.patterns.size() == 1);
  CHECK(std::as_const(doc).find_layer(second)->layer_style().pattern_overlays.empty());
  MainWindowTestAccess::redo(window);
  CHECK(std::as_const(doc).find_layer(second)->layer_style().pattern_overlays.front().pattern_id == alias);
  CHECK(window.style_library().remove_style(preset));
}

void ui_batch_shape_editor_entries_and_document_switch() {
  VectorSettingsGuard guard;
  MainWindow window; show_window(window);
  auto& doc = MainWindowTestAccess::document(window);
  const auto first = doc.allocate_layer_id(), second = doc.allocate_layer_id();
  doc.add_layer(rectangle(first, 10, 130, {}, {210, 20, 30}));
  doc.add_layer(rectangle(second, 210, 30, {}, {10, 180, 40}));
  select_batch_layers(window, {first, second});
  auto* list = field<QListWidget>(window, "layerList");
  const auto badge = [&] {
    auto* item = require_layer_item(*list, QString::fromStdString("Rectangle " + std::to_string(second)));
    return field<QToolButton>(*list->itemWidget(item), "layerVectorBadgeButton");
  };
  // Each entry opens the stay-open Shape Appearance window (GitHub issue 694) on the
  // selection as it is; the window is closed again before the next one.
  const auto shape_window = [&]() -> QDialog* {
    auto* shown = window.findChild<QDialog*>("shapeAppearanceWindow");
    return shown != nullptr && shown->isVisible() ? shown : nullptr;
  };
  const auto opened_on = [&](int count) {
    const bool seen = process_events_until([&] { return shape_window() != nullptr; }, 2000);
    CHECK(seen);
    auto* shown = shape_window();
    if (shown == nullptr) return false;
    CHECK(list->selectedItems().size() == count);
    auto* summary = shown->findChild<QLabel*>("shapeAppearanceSelectionSummary");
    if (count > 1) {
      CHECK(summary != nullptr && summary->text().contains("2 layers selected"));
    } else {
      CHECK(summary == nullptr);
    }
    shown->reject();
    QApplication::processEvents();
    return shape_window() == nullptr;
  };
  badge()->click();
  CHECK(opened_on(2));
  select_batch_layers(window, {first});
  badge()->click();
  CHECK(opened_on(1));
  CHECK(doc.active_layer_id() == second);
  select_batch_layers(window, {first, second});
  auto* canvas = require_canvas(window);
  require_action(window, "toolPathSelectAction")->trigger();
  QApplication::processEvents();
  send_double_click(*canvas, canvas->widget_position_for_document_point(QPoint(60, 50)));
  CHECK(opened_on(2));
  CHECK(list->selectedItems().size() == 2);
  QTimer::singleShot(0, guarded([&] {
    auto* menu = window.findChild<QMenu*>("layerContextMenu");
    CHECK(menu);
    auto* action = field<QAction>(*menu, "layerContextEditShapeAppearanceAction");
    menu->setActiveAction(action);
    send_key(*menu, Qt::Key_Return);
  }));
  CHECK(QMetaObject::invokeMethod(list, "customContextMenuRequested", Qt::DirectConnection,
      Q_ARG(QPoint, list->visualItemRect(list->currentItem()).center())));
  CHECK(opened_on(2));
  require_action_by_text(window, QStringLiteral("Rect"))->trigger();
  field<QDoubleSpinBox>(window, "vectorStrokeWidthSpin")->setValue(16);
  Document other(32, 32, PixelFormat::rgba8());
  other.add_pixel_layer("Other", PixelBuffer(32, 32, PixelFormat::rgba8()));
  window.add_document_session(std::move(other), QStringLiteral("Other document"));
  CHECK(std::as_const(doc).find_layer(first)->vector_shape()->stroke.width == 16);
  CHECK(std::as_const(doc).find_layer(second)->vector_shape()->stroke.width == 16);
  CHECK(MainWindowTestAccess::document(window).width() == 32);
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == 0);
}

void ui_batch_shape_toolbar_pattern_collision() {
  VectorSettingsGuard guard;
  MainWindow window; show_window(window);
  auto& doc = MainWindowTestAccess::document(window);
  PatternResource embedded;
  embedded.id = generate_pattern_uuid(); embedded.name = "Embedded red";
  embedded.tile = solid_pixels(3, 3, PixelFormat::rgba8(), QColor(190, 20, 30));
  doc.metadata().patterns.adopt(embedded);
  const auto storage_id = window.pattern_library().add_pattern("Batch green",
      solid_pixels(2, 2, PixelFormat::rgba8(), QColor(30, 180, 40)), {}, QString::fromStdString(embedded.id));
  CHECK(!storage_id.isEmpty());
  const auto first = doc.allocate_layer_id(), second = doc.allocate_layer_id();
  for (const auto id : {first, second}) {
    auto layer = rectangle(id, id == first ? 10 : 210, 80, {}, {});
    auto content = *std::as_const(layer).vector_shape();
    content.fill.kind = VectorFillKind::Pattern;
    content.fill.pattern_id = embedded.id;
    content.fill.pattern_scale = id == first ? 1.0 : 2.5;
    layer.set_vector_shape(std::move(content));
    doc.add_layer(std::move(layer));
  }
  select_batch_layers(window, {first, second});
  require_action_by_text(window, QStringLiteral("Rect"))->trigger();
  const auto before = MainWindowTestAccess::active_session_undo_depth(window);
  QTimer::singleShot(0, [&] {
    auto* menu = field<QMenu>(window, "vectorFillPaintMenu");
    QTimer::singleShot(0, guarded([&] {
      auto* manager = appearance_dialog("patternManagerDialog");
      CHECK(field<QLineEdit>(*manager, "patternManagerNameEdit")->text() == "Batch green");
      field<QPushButton>(*manager, "patternManagerUseButton")->click();
    }));
    field<QAction>(*menu, "vectorFillPatternAction")->trigger();
    menu->close();
  });
  field<QToolButton>(window, "vectorFillSwatchButton")->click();
  const auto alias = std::as_const(doc).find_layer(first)->vector_shape()->fill.pattern_id;
  CHECK(alias != embedded.id);
  CHECK(std::as_const(doc).find_layer(second)->vector_shape()->fill.pattern_id == alias);
  CHECK(std::as_const(doc).find_layer(second)->vector_shape()->fill.pattern_scale == 2.5);
  CHECK(std::as_const(doc).metadata().patterns.patterns.size() == 2);
  CHECK(std::as_const(doc).metadata().patterns.find(alias)->tile.pixel(0, 0)[1] == 180);
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == before + 1);
  MainWindowTestAccess::undo(window);
  CHECK(std::as_const(doc).metadata().patterns.patterns.size() == 1);
  CHECK(std::as_const(doc).find_layer(second)->vector_shape()->fill.pattern_id == embedded.id);
  CHECK(window.pattern_library().remove_pattern(storage_id));
}

void ui_batch_shape_toolbar_undo_selection_and_psd() {
  VectorSettingsGuard guard;
  MainWindow window; show_window(window);
  auto& doc = MainWindowTestAccess::document(window);
  const auto first = doc.allocate_layer_id(), second = doc.allocate_layer_id();
  doc.add_layer(rectangle(first, 10, 130, {}, {210, 20, 30}));
  doc.add_layer(rectangle(second, 210, 30, {1, 3, 5, 7}, {10, 180, 40}));
  select_batch_layers(window, {first, second});
  require_action_by_text(window, QStringLiteral("Rect"))->trigger();
  const auto before = MainWindowTestAccess::active_session_undo_depth(window);
  field<QDoubleSpinBox>(window, "vectorStrokeWidthSpin")->setValue(11);
  // The pending edit finishes against its original targets before selection changes.
  select_batch_layers(window, {first});
  CHECK(std::as_const(doc).find_layer(first)->vector_shape()->stroke.width == 11);
  CHECK(std::as_const(doc).find_layer(second)->vector_shape()->stroke.width == 11);
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == before + 1);
  MainWindowTestAccess::undo(window);
  CHECK(std::as_const(doc).find_layer(second)->vector_shape()->stroke.width == static_cast<double>(second));
  MainWindowTestAccess::redo(window);
  select_batch_layers(window, {first, second});
  field<QSpinBox>(window, "shapeCornerRadiusSpin")->setValue(120);
  CHECK(process_events_until([&] {
    return std::as_const(doc).find_layer(second)->vector_shape()->origination.front().corner_radii[0] == 120;
  }));
  const auto* shape = std::as_const(doc).find_layer(second)->vector_shape();
  CHECK(shape->origination.front().left == 210 && shape->origination.front().right == 240);
  for (auto radius : shape->origination.front().corner_radii) CHECK(radius == 120);
  for (bool psb : {false, true}) {
    const auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(doc, {psb});
    const auto reopened = patchy::psd::DocumentIo::read(bytes);
    const auto found = std::find_if(reopened.layers().begin(), reopened.layers().end(), [&](const auto& layer) {
      return layer.name() == "Rectangle " + std::to_string(second);
    });
    CHECK(found != reopened.layers().end() && found->vector_shape());
    CHECK(found->vector_shape()->stroke.width == 11);
    CHECK(found->vector_shape()->origination.front().corner_radii[0] == 120);
    ensure_artifact_dir();
    patchy::psd::DocumentIo::write_layered_rgb8_file(doc,
        std::filesystem::path("test-artifacts") / (psb ? "batch-appearance.psb" : "batch-appearance.psd"), {psb});
  }
  field<QSpinBox>(window, "shapeCornerRadiusSpin")->setValue(0);
  QMetaObject::invokeMethod(field<QSpinBox>(window, "shapeCornerRadiusSpin"), "editingFinished", Qt::DirectConnection);
  for (const auto id : {first, second}) {
    const auto& content = *std::as_const(doc).find_layer(id)->vector_shape();
    for (const auto radius : content.origination.front().corner_radii) CHECK(radius == 0);
    for (const auto& anchor : content.path.subpaths.front().anchors) {
      CHECK(anchor.in_x == anchor.anchor_x && anchor.in_y == anchor.anchor_y);
      CHECK(anchor.out_x == anchor.anchor_x && anchor.out_y == anchor.anchor_y);
    }
  }
  auto* second_layer = doc.find_layer(second);
  second_layer->set_lock_flags(kLayerLockAll);
  const auto radius_before = MainWindowTestAccess::active_session_undo_depth(window);
  select_batch_layers(window, {second});
  auto* spin = field<QSpinBox>(window, "shapeCornerRadiusSpin");
  spin->setValue(20);
  QMetaObject::invokeMethod(spin, "editingFinished", Qt::DirectConnection);
  CHECK(require_canvas(window)->shape_corner_radius() == 20);
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == radius_before);
  select_batch_layers(window, {first});
  CHECK(spin->value() == 0);
  auto* edit = spin->findChild<QLineEdit*>();
  QMetaObject::invokeMethod(edit, "textEdited", Qt::DirectConnection, Q_ARG(QString, edit->text()));
  QMetaObject::invokeMethod(spin, "editingFinished", Qt::DirectConnection);
  CHECK(require_canvas(window)->shape_corner_radius() == 0);
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == radius_before);
}

// The heads these fixture lines carry are stored sizes, 5 and 10 times the weight (the default
// before GitHub #813), so the tests that edit them also show a stored size outliving the default.
void give_stored_line_heads(LiveShapeParams& params) {
  if (!params.arrow_start && !params.arrow_end) return;
  params.arrow_width = params.line_weight * 5.0; params.arrow_length = params.line_weight * 10.0;
}

Layer line_layer(LayerId id, double weight, bool arrow_start, bool arrow_end) {
  Layer layer(id, "Line " + std::to_string(id), PixelBuffer());
  LiveShapeParams params;
  params.kind = LiveShapeKind::Line;
  params.line_start_x = 60; params.line_start_y = 80.0 * static_cast<double>(id);
  params.line_end_x = 400; params.line_end_y = params.line_start_y;
  params.line_weight = weight; params.arrow_start = arrow_start; params.arrow_end = arrow_end;
  give_stored_line_heads(params);
  params.index = static_cast<int>(id);
  VectorShapeContent content;
  content.path.subpaths = generate_live_shape_subpaths(params);
  if (const auto bounds = content.path.bounds()) {
    params.left = bounds->left; params.top = bounds->top; params.right = bounds->right; params.bottom = bounds->bottom;
  }
  content.origination.push_back(params);
  content.fill.kind = VectorFillKind::Solid; content.fill.color = {0, 0, 0};
  layer.set_vector_shape(std::move(content));
  layer.metadata()[kLayerMetadataVectorShape] = "1";
  update_vector_shape_raster(layer, Rect::from_size(600, 400), nullptr);
  return layer;
}

const LiveShapeParams& line_params(const Document& doc, LayerId id) {
  return std::as_const(doc).find_layer(id)->vector_shape()->origination.front();
}

// GitHub #622: the Line bar's Weight and arrowhead toggles edit a selected line, one undo
// step each, and show the selected line's values.
void ui_line_options_bar_edits_selected_line() {
  SettingsValueRestorer arrow_start_setting(QStringLiteral("tools/lineArrowStart"));
  SettingsValueRestorer arrow_end_setting(QStringLiteral("tools/lineArrowEnd"));
  VectorSettingsGuard guard;
  MainWindow window; show_window(window);
  auto& doc = MainWindowTestAccess::document(window);
  const auto first = doc.allocate_layer_id(), second = doc.allocate_layer_id();
  doc.add_layer(line_layer(first, 10, false, false));
  doc.add_layer(line_layer(second, 12, true, false));
  require_action_by_text(window, QStringLiteral("Line"))->trigger();
  auto* weight = field<QDoubleSpinBox>(window, "vectorLineWeightSpin");
  auto* arrow_start = field<QPushButton>(window, "lineArrowStartButton");
  auto* arrow_end = field<QPushButton>(window, "lineArrowEndButton");
  // Selecting a line shows its weight and heads.
  select_batch_layers(window, {second});
  CHECK(weight->value() == 12);
  CHECK(arrow_start->isChecked() && !arrow_end->isChecked());
  select_batch_layers(window, {first});
  CHECK(weight->value() == 10);
  CHECK(!arrow_start->isChecked() && !arrow_end->isChecked());

  const auto before = MainWindowTestAccess::active_session_undo_depth(window);
  // A spin drag is one undo step.
  weight->setValue(14);
  weight->setValue(16);
  QMetaObject::invokeMethod(weight, "editingFinished", Qt::DirectConnection);
  CHECK(line_params(doc, first).line_weight == 16);
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == before + 1);
  CHECK(line_params(doc, second).line_weight == 12);
  // The layer's outline follows: a 16 px band around y = 80.
  const auto bounds = std::as_const(doc).find_layer(first)->vector_shape()->path.bounds();
  CHECK(bounds && std::abs(bounds->bottom - bounds->top - 16.0) < 1e-6);

  arrow_end->click();
  CHECK(line_params(doc, first).arrow_end && !line_params(doc, first).arrow_start);
  // A head switched on for a line that stores no size: 400% by 500% of the weight (GitHub #813).
  CHECK(line_params(doc, first).arrow_width == 64 && line_params(doc, first).arrow_length == 80);
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == before + 2);
  // A weight change rescales the heads.
  weight->setValue(8);
  QMetaObject::invokeMethod(weight, "editingFinished", Qt::DirectConnection);
  CHECK(line_params(doc, first).line_weight == 8);
  CHECK(line_params(doc, first).arrow_width == 32 && line_params(doc, first).arrow_length == 40);
  arrow_start->click();
  CHECK(line_params(doc, first).arrow_start && line_params(doc, first).arrow_end);
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == before + 4);
  // Saved and reopened, the heads and weight survive in the live-shape data.
  const auto reopened = patchy::psd::DocumentIo::read(patchy::psd::DocumentIo::write_layered_rgb8(doc, {}));
  const auto found = std::find_if(reopened.layers().begin(), reopened.layers().end(),
                                  [&](const auto& layer) { return layer.name() == "Line " + std::to_string(first); });
  CHECK(found != reopened.layers().end() && found->vector_shape() && found->vector_shape()->origination.size() == 1);
  CHECK(found->vector_shape()->origination.front().line_weight == 8);
  CHECK(found->vector_shape()->origination.front().arrow_start && found->vector_shape()->origination.front().arrow_end);

  MainWindowTestAccess::undo(window);
  CHECK(!line_params(doc, first).arrow_start && line_params(doc, first).arrow_end);
  MainWindowTestAccess::undo(window);
  CHECK(line_params(doc, first).line_weight == 16 && line_params(doc, first).arrow_width == 64);
  MainWindowTestAccess::undo(window);
  CHECK(!line_params(doc, first).arrow_end);
  MainWindowTestAccess::undo(window);
  CHECK(line_params(doc, first).line_weight == 10);
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == before);
  // Two lines: one click sets both.
  select_batch_layers(window, {first, second});
  {
    const QSignalBlocker blocker(arrow_end);
    arrow_end->setChecked(false);
  }
  arrow_end->click();
  CHECK(line_params(doc, first).arrow_end && line_params(doc, second).arrow_end);
  CHECK(line_params(doc, second).arrow_start && line_params(doc, second).arrow_width == 60);
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == before + 1);
}

// GitHub #622: Shape Appearance has Start and End arrowhead checkboxes for a line; they
// preview live, Cancel restores the line, OK is one undo step.
bool inside(const QWidget* widget, const char* group);

// GitHub #622 follow-up 3: the Start / End row is labeled Heads:, in the Arrowheads label
// column (the same left edge as Width:) and on the checkboxes' line.
void check_heads_label(QDialog& dialog) {
  auto* label = field<QLabel>(dialog, "shapeArrowHeadsLabel");
  auto* start = field<QCheckBox>(dialog, "shapeGeometryLineArrowStartCheck");
  if (label == nullptr || start == nullptr) return;
  CHECK(label->text() == QStringLiteral("Heads:"));
  CHECK(label->isVisible() && inside(label, "shapeArrowheadsGroup"));
  QLabel* width_label = nullptr;
  for (auto* candidate : dialog.findChildren<QLabel*>())
    if (candidate->text() == QStringLiteral("Width:") && inside(candidate, "shapeArrowheadsGroup"))
      width_label = candidate;
  CHECK(width_label != nullptr);
  if (width_label != nullptr)
    CHECK(label->mapTo(&dialog, QPoint(0, 0)).x() == width_label->mapTo(&dialog, QPoint(0, 0)).x());
  const auto label_middle = label->mapTo(&dialog, label->rect().center()).y();
  const auto start_top = start->mapTo(&dialog, QPoint(0, 0)).y();
  CHECK(label_middle >= start_top && label_middle <= start_top + start->height());
  CHECK(label->mapTo(&dialog, QPoint(label->width(), 0)).x() <= start->mapTo(&dialog, QPoint(0, 0)).x());
}

void ui_shape_appearance_line_arrowheads() {
  VectorSettingsGuard guard;
  MainWindow window; show_window(window);
  auto& doc = MainWindowTestAccess::document(window);
  const auto id = doc.allocate_layer_id();
  doc.add_layer(line_layer(id, 6, false, true));
  select_batch_layers(window, {id});
  const auto before = MainWindowTestAccess::active_session_undo_depth(window);
  when_dialog_visible(QStringLiteral("shapeAppearanceDialog"), [&](QDialog& dialog) {
    auto* start = field<QCheckBox>(dialog, "shapeGeometryLineArrowStartCheck");
    auto* end = field<QCheckBox>(dialog, "shapeGeometryLineArrowEndCheck");
    CHECK(!start->isChecked() && end->isChecked());
    check_heads_label(dialog);
    start->setChecked(true);
    end->setChecked(false);
    CHECK(process_events_until([&] { return line_params(doc, id).arrow_start && !line_params(doc, id).arrow_end; }));
    dialog.reject();
  });
  MainWindowTestAccess::edit_active_shape_appearance(window);
  CHECK(process_events_until([&] { return !require_canvas(window)->processing_operation_active(); }));
  CHECK(!line_params(doc, id).arrow_start && line_params(doc, id).arrow_end);
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == before);

  when_dialog_visible(QStringLiteral("shapeAppearanceDialog"), [&](QDialog& dialog) {
    field<QCheckBox>(dialog, "shapeGeometryLineArrowStartCheck")->setChecked(true);
    field<QDoubleSpinBox>(dialog, "shapeGeometryLineWeightSpin")->setValue(9);
    QApplication::processEvents();
    save_widget_artifact("ui_shape_appearance_line_arrowheads", dialog);
    dialog.accept();
  });
  MainWindowTestAccess::edit_active_shape_appearance(window);
  CHECK(line_params(doc, id).arrow_start && line_params(doc, id).arrow_end);
  CHECK(line_params(doc, id).line_weight == 9);
  CHECK(line_params(doc, id).arrow_width == 45 && line_params(doc, id).arrow_length == 90);
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == before + 1);
  MainWindowTestAccess::undo(window);
  CHECK(!line_params(doc, id).arrow_start && line_params(doc, id).line_weight == 6);
}

// GitHub #622 follow-up: Shape Appearance's Arrowheads section sets a line's head Width and
// Length (percent of the weight) and Concavity, previews live, OK is one undo step, the
// sizes survive a PSD save, and a later weight change keeps the line's own proportions.
void ui_shape_appearance_arrowhead_size() {
  SettingsValueRestorer arrow_start_setting(QStringLiteral("tools/lineArrowStart"));
  SettingsValueRestorer arrow_end_setting(QStringLiteral("tools/lineArrowEnd"));
  VectorSettingsGuard guard;
  MainWindow window; show_window(window);
  auto& doc = MainWindowTestAccess::document(window);
  const auto id = doc.allocate_layer_id(), bare = doc.allocate_layer_id();
  doc.add_layer(line_layer(id, 6, false, true));
  doc.add_layer(line_layer(bare, 4, false, false));
  // A line without heads: the size rows wait for one; Cancel keeps the line.
  select_batch_layers(window, {bare});
  when_dialog_visible(QStringLiteral("shapeAppearanceDialog"), [&](QDialog& dialog) {
    CHECK(dialog.findChild<QWidget*>(QStringLiteral("shapeArrowheadsGroup")) != nullptr);
    auto* width = field<QSpinBox>(dialog, "shapeArrowWidthSpin");
    CHECK(!width->isEnabled() && !field<QSpinBox>(dialog, "shapeArrowConcavitySpin")->isEnabled());
    field<QCheckBox>(dialog, "shapeGeometryLineArrowEndCheck")->setChecked(true);
    CHECK(width->isEnabled());
    CHECK(process_events_until([&] { return line_params(doc, bare).arrow_end; }));
    dialog.reject();
  });
  MainWindowTestAccess::edit_active_shape_appearance(window);
  CHECK(process_events_until([&] { return !require_canvas(window)->processing_operation_active(); }));
  CHECK(!line_params(doc, bare).arrow_end);

  select_batch_layers(window, {id});
  const auto before = MainWindowTestAccess::active_session_undo_depth(window);
  when_dialog_visible(QStringLiteral("shapeAppearanceDialog"), [&](QDialog& dialog) {
    auto* width = field<QSpinBox>(dialog, "shapeArrowWidthSpin");
    auto* length = field<QSpinBox>(dialog, "shapeArrowLengthSpin");
    auto* concavity = field<QSpinBox>(dialog, "shapeArrowConcavitySpin");
    CHECK(width->value() == 500 && length->value() == 1000 && concavity->value() == 0);
    CHECK(width->isEnabled() && width->minimum() == 10 && width->maximum() == 100000);
    CHECK(length->minimum() == 10 && length->maximum() == 100000);
    CHECK(concavity->minimum() == -50 && concavity->maximum() == 50);
    width->setValue(300);
    length->setValue(800);
    concavity->setValue(25);
    CHECK(process_events_until([&] {
      const auto& params = line_params(doc, id);
      return params.arrow_width == 18 && params.arrow_length == 48 && params.arrow_concavity == 25;
    }));
    CHECK(process_events_until([&] { return !require_canvas(window)->processing_operation_active(); }));
    save_widget_artifact("ui_shape_appearance_arrowhead_size", dialog);
    dialog.accept();
  });
  MainWindowTestAccess::edit_active_shape_appearance(window);
  CHECK(line_params(doc, id).arrow_width == 18 && line_params(doc, id).arrow_length == 48);
  CHECK(line_params(doc, id).arrow_concavity == 25 && line_params(doc, id).line_weight == 6);
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == before + 1);
  // The heads are 18 px wide: the layer's outline is that tall.
  const auto bounds = std::as_const(doc).find_layer(id)->vector_shape()->path.bounds();
  CHECK(bounds && std::abs(bounds->bottom - bounds->top - 18.0) < 1e-6);
  {
    // The concave end head, zoomed in, for the review.
    auto* canvas = require_canvas(window);
    const auto& params = line_params(doc, id);
    canvas->zoom_to_document_rect(QRect(static_cast<int>(params.line_end_x) - 100,
                                        static_cast<int>(params.line_end_y) - 30, 120, 60));
    QApplication::processEvents();
    save_widget_artifact("ui_shape_appearance_arrowhead_canvas", *canvas);
  }

  // A Line bar weight change keeps the 300% / 800% proportions.
  require_action_by_text(window, QStringLiteral("Line"))->trigger();
  select_batch_layers(window, {id});
  auto* weight = field<QDoubleSpinBox>(window, "vectorLineWeightSpin");
  weight->setValue(10);
  QMetaObject::invokeMethod(weight, "editingFinished", Qt::DirectConnection);
  CHECK(line_params(doc, id).line_weight == 10);
  CHECK(std::abs(line_params(doc, id).arrow_width - 30) < 1e-9 && std::abs(line_params(doc, id).arrow_length - 80) < 1e-9);
  CHECK(line_params(doc, id).arrow_concavity == 25);
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == before + 2);
  // And so does the dialog's Weight field.
  when_dialog_visible(QStringLiteral("shapeAppearanceDialog"), [&](QDialog& dialog) {
    CHECK(field<QSpinBox>(dialog, "shapeArrowWidthSpin")->value() == 300);
    field<QDoubleSpinBox>(dialog, "shapeGeometryLineWeightSpin")->setValue(4);
    QApplication::processEvents();
    dialog.accept();
  });
  MainWindowTestAccess::edit_active_shape_appearance(window);
  CHECK(std::abs(line_params(doc, id).arrow_width - 12) < 1e-9 && std::abs(line_params(doc, id).arrow_length - 32) < 1e-9);

  // Saved and reopened, the head sizes and concavity survive.
  const auto reopened = patchy::psd::DocumentIo::read(patchy::psd::DocumentIo::write_layered_rgb8(doc, {}));
  const auto found = std::find_if(reopened.layers().begin(), reopened.layers().end(),
                                  [&](const auto& layer) { return layer.name() == "Line " + std::to_string(id); });
  CHECK(found != reopened.layers().end() && found->vector_shape() && found->vector_shape()->origination.size() == 1);
  const auto& saved = found->vector_shape()->origination.front();
  CHECK(std::abs(saved.arrow_width - 12) < 1e-9 && std::abs(saved.arrow_length - 32) < 1e-9);
  CHECK(saved.arrow_concavity == 25 && saved.line_weight == 4);

  MainWindowTestAccess::undo(window);
  MainWindowTestAccess::undo(window);
  CHECK(line_params(doc, id).line_weight == 6 && line_params(doc, id).arrow_width == 18);
  MainWindowTestAccess::undo(window);
  CHECK(line_params(doc, id).arrow_width == 30 && line_params(doc, id).arrow_length == 60);
  CHECK(line_params(doc, id).arrow_concavity == 0);
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == before);
}

// GitHub #622 follow-up: with several lines selected the Arrowheads fields show mixed values
// and a field applies on its own: Width 300% gives each line 3 times its own weight and
// leaves the weights and heads alone.
void ui_shape_appearance_arrowheads_multiple_lines() {
  VectorSettingsGuard guard;
  MainWindow window; show_window(window);
  auto& doc = MainWindowTestAccess::document(window);
  const auto first = doc.allocate_layer_id(), second = doc.allocate_layer_id();
  doc.add_layer(line_layer(first, 10, false, true));
  doc.add_layer(line_layer(second, 4, true, true));
  select_batch_layers(window, {first, second});
  const auto before = MainWindowTestAccess::active_session_undo_depth(window);
  when_dialog_visible(QStringLiteral("shapeAppearanceDialog"), [&](QDialog& dialog) {
    CHECK(dialog.findChild<QLabel*>(QStringLiteral("shapeArrowheadSelectionSummary")) != nullptr);
    check_heads_label(dialog);
    auto* weight = field<QDoubleSpinBox>(dialog, "shapeGeometryLineWeightSpin");
    auto* width = field<QSpinBox>(dialog, "shapeArrowWidthSpin");
    CHECK(weight->property("appearanceMixed").toBool());
    CHECK(field<QCheckBox>(dialog, "shapeGeometryLineArrowStartCheck")->property("appearanceMixed").toBool());
    CHECK(!width->property("appearanceMixed").toBool() && width->value() == 500 && width->isEnabled());
    width->setValue(300);
    CHECK(process_events_until([&] {
      return line_params(doc, first).arrow_width == 30 && line_params(doc, second).arrow_width == 12;
    }));
    dialog.accept();
  });
  MainWindowTestAccess::edit_active_shape_appearance(window);
  CHECK(line_params(doc, first).arrow_width == 30 && line_params(doc, second).arrow_width == 12);
  CHECK(line_params(doc, first).line_weight == 10 && line_params(doc, second).line_weight == 4);
  CHECK(line_params(doc, first).arrow_length == 100 && line_params(doc, second).arrow_length == 40);
  CHECK(!line_params(doc, first).arrow_start && line_params(doc, second).arrow_start);
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == before + 1);
  MainWindowTestAccess::undo(window);
  CHECK(line_params(doc, first).arrow_width == 50 && line_params(doc, second).arrow_width == 20);
}

Layer polygon_layer(LayerId id, double left, int sides, int inset) {
  Layer layer(id, "Polygon " + std::to_string(id), PixelBuffer());
  LiveShapeParams params;
  params.kind = LiveShapeKind::Polygon;
  params.left = left; params.top = 40; params.right = left + 100; params.bottom = 140;
  params.polygon_sides = sides; params.polygon_star_inset = inset;
  params.index = static_cast<int>(id);
  populate_live_shape_box_corners(params);
  VectorShapeContent content;
  content.path.subpaths = generate_live_shape_subpaths(params);
  content.origination.push_back(params);
  content.fill.kind = VectorFillKind::Solid; content.fill.color = {40, 90, 200};
  layer.set_vector_shape(std::move(content));
  layer.metadata()[kLayerMetadataVectorShape] = "1";
  update_vector_shape_raster(layer, Rect::from_size(600, 400), nullptr);
  return layer;
}

// A plain path with no live shape: a triangle stamped into a box, as the Custom Shape tool
// writes one (or the Pen draws one).
Layer path_layer(LayerId id, double left, double top, double width, double height) {
  Layer layer(id, "Custom Shape " + std::to_string(id), PixelBuffer());
  PathSubpath triangle;
  for (const auto& [x, y] : {std::pair{0.5, 0.0}, std::pair{1.0, 1.0}, std::pair{0.0, 1.0}})
    triangle.anchors.push_back({x, y, x, y, x, y, false});
  VectorShapeContent content;
  content.path.subpaths.push_back(triangle);
  transform_vector_path(content.path, {width, 0.0, 0.0, height, left, top});
  content.fill.kind = VectorFillKind::Solid; content.fill.color = {200, 60, 40};
  layer.set_vector_shape(std::move(content));
  layer.metadata()[kLayerMetadataVectorShape] = "1";
  update_vector_shape_raster(layer, Rect::from_size(600, 400), nullptr);
  return layer;
}

const VectorShapeContent& shape_content(const Document& doc, LayerId id) {
  return *std::as_const(doc).find_layer(id)->vector_shape();
}

bool box_is(const std::optional<VectorPathBounds>& bounds, double left, double top, double right, double bottom) {
  return bounds && std::abs(bounds->left - left) < 1e-6 && std::abs(bounds->top - top) < 1e-6 &&
         std::abs(bounds->right - right) < 1e-6 && std::abs(bounds->bottom - bottom) < 1e-6;
}

bool inside(const QWidget* widget, const char* group) {
  for (auto* parent = widget != nullptr ? widget->parentWidget() : nullptr; parent != nullptr;
       parent = parent->parentWidget())
    if (parent->objectName() == QLatin1String(group)) return true;
  return false;
}

int dialog_y(QDialog& dialog, const char* name) {
  auto* widget = dialog.findChild<QWidget*>(QLatin1String(name));
  CHECK(widget != nullptr);
  return widget != nullptr ? widget->mapTo(&dialog, QPoint(0, 0)).y() : 0;
}

// GitHub #642, #643: a polygon has Geometry (X, Y, Width, Height) and a Polygon section
// above Edge with Sides and Star inset; edits preview live, Cancel restores, OK is one
// undo step.
void ui_shape_appearance_polygon_geometry_and_sides() {
  VectorSettingsGuard guard;
  MainWindow window; show_window(window);
  auto& doc = MainWindowTestAccess::document(window);
  const auto id = doc.allocate_layer_id();
  doc.add_layer(polygon_layer(id, 60, 5, 0));
  select_batch_layers(window, {id});
  const auto before = MainWindowTestAccess::active_session_undo_depth(window);
  when_dialog_visible(QStringLiteral("shapeAppearanceDialog"), [&](QDialog& dialog) {
    CHECK(field<QDoubleSpinBox>(dialog, "shapeGeometryXSpin")->value() == 60);
    CHECK(field<QDoubleSpinBox>(dialog, "shapeGeometryWidthSpin")->value() == 100);
    CHECK(dialog.findChild<QWidget*>(QStringLiteral("shapeRadiusGroup")) == nullptr);
    auto* sides = field<QSpinBox>(dialog, "shapePolygonSidesSpin");
    auto* inset = field<QSpinBox>(dialog, "shapePolygonStarInsetSpin");
    CHECK(sides->value() == 5 && sides->minimum() == 3 && sides->maximum() == 100);
    CHECK(inset->value() == 0 && inset->minimum() == 0 && inset->maximum() == 99);
    CHECK(inside(sides, "shapePolygonGroup"));
    // Directly above Edge, under Geometry.
    CHECK(dialog_y(dialog, "shapePolygonGroup") > dialog_y(dialog, "shapeGeometryGroup"));
    CHECK(dialog_y(dialog, "shapePolygonGroup") < dialog_y(dialog, "shapeFeatherSpin"));
    sides->setValue(8);
    CHECK(process_events_until([&] { return shape_content(doc, id).origination.front().polygon_sides == 8; }));
    dialog.reject();
  });
  MainWindowTestAccess::edit_active_shape_appearance(window);
  CHECK(process_events_until([&] { return !require_canvas(window)->processing_operation_active(); }));
  CHECK(shape_content(doc, id).origination.front().polygon_sides == 5);
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == before);

  when_dialog_visible(QStringLiteral("shapeAppearanceDialog"), [&](QDialog& dialog) {
    field<QDoubleSpinBox>(dialog, "shapeGeometryXSpin")->setValue(100);
    field<QDoubleSpinBox>(dialog, "shapeGeometryWidthSpin")->setValue(200);
    field<QSpinBox>(dialog, "shapePolygonSidesSpin")->setValue(7);
    field<QSpinBox>(dialog, "shapePolygonStarInsetSpin")->setValue(40);
    CHECK(process_events_until([&] { return !require_canvas(window)->processing_operation_active(); }));
    save_widget_artifact("ui_shape_appearance_polygon_section", dialog);
    dialog.accept();
  });
  MainWindowTestAccess::edit_active_shape_appearance(window);
  const auto& params = shape_content(doc, id).origination.front();
  CHECK(params.kind == LiveShapeKind::Polygon);
  CHECK(params.left == 100 && params.right == 300 && params.top == 40 && params.bottom == 140);
  CHECK(params.polygon_sides == 7 && params.polygon_star_inset == 40);
  // The outline is regenerated: a 7-point star has 14 corners.
  CHECK(shape_content(doc, id).path.subpaths.size() == 1);
  CHECK(shape_content(doc, id).path.subpaths.front().anchors.size() == 14);
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == before + 1);
  MainWindowTestAccess::undo(window);
  CHECK(shape_content(doc, id).origination.front().polygon_sides == 5);
  CHECK(shape_content(doc, id).origination.front().left == 60);
}

// GitHub #788: philipzae's GIMP 3.3 shapes open as Patchy's own kinds, so Shape Appearance
// shows the Line's Arrowheads, the rectangle's Radius and the Polygon section.
void ui_shape_appearance_gimp_shapes_show_live_sections() {
  const auto path = patchy::test::local_fixtures_root() / "xcf-issue-788" / "shapes.xcf";
  patchy::test::skip_unless_exists(path);
  VectorSettingsGuard guard;
  MainWindow window; show_window(window);
  MainWindowTestAccess::open_document_path(window, to_qstring(path));
  QApplication::processEvents();
  const auto& doc = MainWindowTestAccess::document(window);
  const auto layer_named = [&](const QString& prefix) {
    for (const auto& layer : doc.layers()) {
      if (QString::fromStdString(layer.name()).startsWith(prefix)) return layer.id();
    }
    return LayerId{};
  };
  struct Case {
    QString prefix;
    const char* group;
    const char* artifact;
  };
  for (const auto& item : {Case{QStringLiteral("Line: Red 10px"), "shapeArrowheadsGroup", "ui_shape_appearance_gimp_line"},
                           Case{QStringLiteral("Rectangle:"), "shapeRadiusGroup", "ui_shape_appearance_gimp_rectangle"},
                           Case{QStringLiteral("Polygon: 5"), "shapePolygonGroup", "ui_shape_appearance_gimp_polygon"}}) {
    const auto id = layer_named(item.prefix);
    CHECK(id != LayerId{});
    select_batch_layers(window, {id});
    bool shown = false;
    when_dialog_visible(QStringLiteral("shapeAppearanceDialog"), [&](QDialog& dialog) {
      auto* group = dialog.findChild<QWidget*>(QLatin1String(item.group));
      shown = group != nullptr && group->isVisibleTo(&dialog);
      save_widget_artifact(item.artifact, dialog);
      dialog.reject();
    });
    MainWindowTestAccess::edit_active_shape_appearance(window);
    CHECK(process_events_until([&] { return !require_canvas(window)->processing_operation_active(); }));
    if (!shown) std::cout << "  " << item.prefix.toStdString() << ": no " << item.group << '\n';
    CHECK(shown);
  }
}

// GitHub #643: with several polygons selected a Polygon field applies on its own: Star
// inset 30 reaches both and leaves each one's sides.
void ui_shape_appearance_polygons_multiple() {
  VectorSettingsGuard guard;
  MainWindow window; show_window(window);
  auto& doc = MainWindowTestAccess::document(window);
  const auto first = doc.allocate_layer_id(), second = doc.allocate_layer_id();
  doc.add_layer(polygon_layer(first, 40, 5, 0));
  doc.add_layer(polygon_layer(second, 300, 6, 10));
  select_batch_layers(window, {first, second});
  const auto before = MainWindowTestAccess::active_session_undo_depth(window);
  when_dialog_visible(QStringLiteral("shapeAppearanceDialog"), [&](QDialog& dialog) {
    auto* sides = field<QSpinBox>(dialog, "shapePolygonSidesSpin");
    auto* inset = field<QSpinBox>(dialog, "shapePolygonStarInsetSpin");
    CHECK(sides->property("appearanceMixed").toBool() && inset->property("appearanceMixed").toBool());
    inset->setValue(30);
    CHECK(process_events_until([&] {
      return shape_content(doc, first).origination.front().polygon_star_inset == 30 &&
             shape_content(doc, second).origination.front().polygon_star_inset == 30;
    }));
    dialog.accept();
  });
  MainWindowTestAccess::edit_active_shape_appearance(window);
  CHECK(shape_content(doc, first).origination.front().polygon_sides == 5);
  CHECK(shape_content(doc, second).origination.front().polygon_sides == 6);
  CHECK(shape_content(doc, first).origination.front().polygon_star_inset == 30);
  CHECK(shape_content(doc, second).origination.front().polygon_star_inset == 30);
  CHECK(shape_content(doc, second).origination.front().left == 300);
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == before + 1);
  MainWindowTestAccess::undo(window);
  CHECK(shape_content(doc, first).origination.front().polygon_star_inset == 0);
  CHECK(shape_content(doc, second).origination.front().polygon_star_inset == 10);
}

// GitHub #642: a plain path (custom shape, Pen outline) has Geometry: X, Y, Width, Height
// of its bounds; editing them moves and scales the path, one undo step. A layer that holds
// a modeled live shape among other paths gets none (moving it would drop the live shape).
void ui_shape_appearance_custom_path_geometry() {
  VectorSettingsGuard guard;
  MainWindow window; show_window(window);
  auto& doc = MainWindowTestAccess::document(window);
  const auto id = doc.allocate_layer_id();
  doc.add_layer(path_layer(id, 50, 60, 100, 80));
  select_batch_layers(window, {id});
  const auto before = MainWindowTestAccess::active_session_undo_depth(window);
  when_dialog_visible(QStringLiteral("shapeAppearanceDialog"), [&](QDialog& dialog) {
    auto* x = field<QDoubleSpinBox>(dialog, "shapeGeometryXSpin");
    auto* width = field<QDoubleSpinBox>(dialog, "shapeGeometryWidthSpin");
    auto* height = field<QDoubleSpinBox>(dialog, "shapeGeometryHeightSpin");
    CHECK(x->value() == 50 && field<QDoubleSpinBox>(dialog, "shapeGeometryYSpin")->value() == 60);
    CHECK(width->value() == 100 && height->value() == 80);
    CHECK(inside(x, "shapeGeometryGroup"));
    // The proportion link works here too.
    field<QToolButton>(dialog, "shapeGeometryLinkButton")->setChecked(true);
    width->setValue(200);
    CHECK(height->value() == 160);
    x->setValue(120);
    CHECK(process_events_until([&] { return box_is(shape_content(doc, id).path.bounds(), 120, 60, 320, 220); }));
    dialog.accept();
  });
  MainWindowTestAccess::edit_active_shape_appearance(window);
  CHECK(box_is(shape_content(doc, id).path.bounds(), 120, 60, 320, 220));
  // Still the same triangle: the apex in the middle of the top edge.
  const auto& apex = shape_content(doc, id).path.subpaths.front().anchors.front();
  CHECK(std::abs(apex.anchor_x - 220) < 1e-6 && std::abs(apex.anchor_y - 60) < 1e-6);
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == before + 1);
  MainWindowTestAccess::undo(window);
  CHECK(box_is(shape_content(doc, id).path.bounds(), 50, 60, 150, 140));

  // A merged layer holding a live rectangle and a plain path: no box to move.
  auto merged = rectangle(doc.allocate_layer_id(), 300, 60, {}, {0, 0, 0});
  auto merged_content = *std::as_const(merged).vector_shape();
  const auto extra_layer = path_layer(merged.id(), 400, 200, 50, 50);
  auto extra = *extra_layer.vector_shape();
  extra.path.subpaths.front().shape_group = merged_content.path.next_shape_group();
  merged_content.path.subpaths.push_back(extra.path.subpaths.front());
  merged.set_vector_shape(merged_content);
  const auto settings = shape_appearance_settings(merged);
  CHECK(!settings.geometry && !settings.path_box);
}

// GitHub #644: a plain-path layer's Geometry ends with the Custom Shape tool's Shape picker,
// opening with no shape chosen. A pick replaces the outline with that shape fitted to the
// box shown (edits included), previews live, Cancel restores, OK is one undo step; with
// several layers selected each gets the shape in its own box.
void ui_shape_appearance_custom_shape_picker() {
  VectorSettingsGuard guard;
  MainWindow window; show_window(window);
  auto& doc = MainWindowTestAccess::document(window);
  const auto id = doc.allocate_layer_id(), other = doc.allocate_layer_id();
  doc.add_layer(path_layer(id, 50, 60, 100, 80));
  doc.add_layer(path_layer(other, 300, 100, 60, 120));
  const auto original_path = shape_content(doc, id).path;
  select_batch_layers(window, {id});
  const auto before = MainWindowTestAccess::active_session_undo_depth(window);
  std::size_t picked_subpaths = 0;
  when_dialog_visible(QStringLiteral("shapeAppearanceDialog"), [&](QDialog& dialog) {
    auto* combo = field<QComboBox>(dialog, "shapeGeometryCustomShapeCombo");
    CHECK(combo->currentIndex() == -1 && combo->count() > 0);
    CHECK(inside(combo, "shapeGeometryGroup"));
    CHECK(dialog_y(dialog, "shapeGeometryCustomShapeCombo") > dialog_y(dialog, "shapeGeometryHeightSpin"));
    combo->setCurrentIndex(0);
    CHECK(process_events_until([&] { return shape_content(doc, id).path != original_path; }));
    dialog.reject();
  });
  MainWindowTestAccess::edit_active_shape_appearance(window);
  CHECK(process_events_until([&] { return !require_canvas(window)->processing_operation_active(); }));
  CHECK(shape_content(doc, id).path == original_path);
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == before);

  when_dialog_visible(QStringLiteral("shapeAppearanceDialog"), [&](QDialog& dialog) {
    field<QDoubleSpinBox>(dialog, "shapeGeometryWidthSpin")->setValue(150);
    auto* combo = field<QComboBox>(dialog, "shapeGeometryCustomShapeCombo");
    const auto& library = MainWindowTestAccess::custom_shape_library(window);
    const auto* entry = library.find_entry_by_shape_id(combo->itemData(1).toString());
    CHECK(entry != nullptr);
    picked_subpaths = entry != nullptr ? entry->path.subpaths.size() : 0;
    combo->setCurrentIndex(1);
    CHECK(process_events_until([&] { return !require_canvas(window)->processing_operation_active(); }));
    save_widget_artifact("ui_shape_appearance_custom_shape_picker", dialog);
    dialog.accept();
  });
  MainWindowTestAccess::edit_active_shape_appearance(window);
  CHECK(shape_content(doc, id).path.subpaths.size() == picked_subpaths);
  CHECK(box_is(shape_content(doc, id).path.bounds(), 50, 60, 200, 140));
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == before + 1);
  MainWindowTestAccess::undo(window);
  CHECK(shape_content(doc, id).path == original_path);

  // Two plain-path layers: no single-layer box, the picker alone, each layer's own box.
  select_batch_layers(window, {id, other});
  when_dialog_visible(QStringLiteral("shapeAppearanceDialog"), [&](QDialog& dialog) {
    CHECK(dialog.findChild<QWidget*>(QStringLiteral("shapeGeometryXSpin")) == nullptr);
    auto* combo = field<QComboBox>(dialog, "shapeGeometryCustomShapeCombo");
    CHECK(combo->currentIndex() == -1);
    combo->setCurrentIndex(1);
    QApplication::processEvents();
    dialog.accept();
  });
  MainWindowTestAccess::edit_active_shape_appearance(window);
  CHECK(shape_content(doc, id).path.subpaths.size() == picked_subpaths);
  CHECK(shape_content(doc, other).path.subpaths.size() == picked_subpaths);
  CHECK(box_is(shape_content(doc, id).path.bounds(), 50, 60, 150, 140));
  CHECK(box_is(shape_content(doc, other).path.bounds(), 300, 100, 360, 220));
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == before + 1);
}

// GitHub #797, #798: the reporter's Photoshop polygons (the equivalent fixture) open as live
// polygons, and Shape Appearance's Polygon section shows the rounded one's Radius, 25, and edits
// it as one undo step. The Polygon tool's options bar Radius rounds a drawn polygon and is kept
// across restarts.
void ui_shape_appearance_polygon_corner_radius() {
  VectorSettingsGuard guard;
  SettingsValueRestorer saved_sides(QStringLiteral("tools/polygonSides"));
  SettingsValueRestorer saved_inset(QStringLiteral("tools/polygonStarInset"));
  SettingsValueRestorer saved_radius(QStringLiteral("tools/polygonCornerRadius"));
  {
    auto settings = app_settings();
    for (const char* key : {"tools/polygonSides", "tools/polygonStarInset", "tools/polygonCornerRadius"})
      settings.remove(QLatin1String(key));
    settings.sync();
  }
  {
    MainWindow window; show_window(window);
    auto& doc = MainWindowTestAccess::document(window);
    // The options bar first, on an empty document: Radius 12 rounds the drawn polygon.
    auto* canvas = require_canvas(window);
    require_action(window, "toolPolygonAction")->trigger();
    QApplication::processEvents();
    auto* radius = window.findChild<QSpinBox*>(QStringLiteral("polygonCornerRadiusSpin"));
    CHECK(radius != nullptr);
    if (radius == nullptr) return;
    CHECK(radius->isVisible());
    CHECK(radius->value() == 0 && radius->maximum() == 512);
    radius->setValue(12);
    QApplication::processEvents();
    CHECK(canvas->polygon_corner_radius() == 12);
    if (auto* options_bar = window.findChild<QToolBar*>(QStringLiteral("Options")); options_bar != nullptr)
      save_widget_artifact("ui_polygon_options_bar_corner_radius", *options_bar);
    drag(*canvas, canvas->widget_position_for_document_point(QPoint(200, 200)),
         canvas->widget_position_for_document_point(QPoint(200, 120)));
    QApplication::processEvents();
    const auto drawn = doc.active_layer_id();
    CHECK(drawn.has_value());
    if (!drawn) return;
    const auto& drawn_params = shape_content(doc, *drawn).origination.front();
    CHECK(drawn_params.kind == LiveShapeKind::Polygon && drawn_params.polygon_corner_radius == 12.0);
    CHECK(shape_content(doc, *drawn).path.subpaths.front().anchors.size() == 10);
    MainWindowTestAccess::save_tool_settings(window);
    CHECK(app_settings().value(QStringLiteral("tools/polygonCornerRadius")).toInt() == 12);

    // The Photoshop file's two polygons, copied in as read.
    const auto photoshop = psd::DocumentIo::read(patchy::test::photoshop_polygon::fixture_psd(), {});
    std::vector<LayerId> photoshop_ids;
    for (const auto& layer : photoshop.layers()) {
      if (layer.vector_shape() == nullptr) continue;
      CHECK(layer.vector_shape()->origination.size() == 1 &&
            layer.vector_shape()->origination.front().kind == LiveShapeKind::Polygon);
      Layer copy(doc.allocate_layer_id(), layer.name(), PixelBuffer());
      copy.set_vector_shape(*layer.vector_shape());
      copy.metadata()[kLayerMetadataVectorShape] = "1";
      update_vector_shape_raster(copy, Rect::from_size(doc.width(), doc.height()), nullptr);
      photoshop_ids.push_back(copy.id());
      doc.add_layer(std::move(copy));
    }
    CHECK(photoshop_ids.size() == 2);
    if (photoshop_ids.size() != 2) return;
    const auto rounded = photoshop_ids[1];
    canvas->set_tool(CanvasTool::Move);
    select_batch_layers(window, {rounded});
    const auto before = MainWindowTestAccess::active_session_undo_depth(window);
    when_dialog_visible(QStringLiteral("shapeAppearanceDialog"), [&](QDialog& dialog) {
      CHECK(dialog.findChild<QWidget*>(QStringLiteral("shapePolygonGroup")) != nullptr);
      CHECK(field<QSpinBox>(dialog, "shapePolygonSidesSpin")->value() == 5);
      auto* corner = field<QDoubleSpinBox>(dialog, "shapePolygonCornerRadiusSpin");
      CHECK(corner->value() == 25.0);
      CHECK(inside(corner, "shapePolygonGroup"));
      save_widget_artifact("ui_shape_appearance_photoshop_polygon_radius", dialog);
      corner->setValue(10.0);
      CHECK(process_events_until(
          [&] { return shape_content(doc, rounded).origination.front().polygon_corner_radius == 10.0; }));
      dialog.accept();
    });
    MainWindowTestAccess::edit_active_shape_appearance(window);
    CHECK(process_events_until([&] { return !require_canvas(window)->processing_operation_active(); }));
    const auto& edited = shape_content(doc, rounded).origination.front();
    CHECK(edited.kind == LiveShapeKind::Polygon && edited.polygon_corner_radius == 10.0);
    CHECK(MainWindowTestAccess::active_session_undo_depth(window) == before + 1);
    MainWindowTestAccess::undo(window);
    CHECK(shape_content(doc, rounded).origination.front().polygon_corner_radius == 25.0);
  }
  // A new window starts with the kept Radius.
  MainWindow again; show_window(again);
  auto* kept = again.findChild<QSpinBox*>(QStringLiteral("polygonCornerRadiusSpin"));
  CHECK(kept != nullptr && kept->value() == 12);
  CHECK(require_canvas(again)->polygon_corner_radius() == 12);
}

// GitHub #798 follow-up: a new Corner radius stops where every side still has a quarter of
// its length straight, wherever it is set (a drawn polygon, the options bar, the Properties
// panel, Shape Appearance), so a large value no longer turns the polygon into a circle. A
// radius a document already stores past that limit is left alone: selecting the polygon and
// editing its Sides keep it and it draws as it did, and it comes back from a PSD the same.
void ui_polygon_corner_radius_edits_keep_a_straight_part_of_each_side() {
  VectorSettingsGuard guard;
  SettingsValueRestorer saved_sides(QStringLiteral("tools/polygonSides"));
  SettingsValueRestorer saved_inset(QStringLiteral("tools/polygonStarInset"));
  SettingsValueRestorer saved_radius(QStringLiteral("tools/polygonCornerRadius"));
  {
    auto settings = app_settings();
    for (const char* key : {"tools/polygonSides", "tools/polygonStarInset", "tools/polygonCornerRadius"})
      settings.remove(QLatin1String(key));
    settings.setValue(QStringLiteral("tools/vectorFillColor"), QStringLiteral("#f2a33a"));
    settings.setValue(QStringLiteral("tools/vectorStrokeEnabled"), false);
    settings.setValue(QStringLiteral("tools/vectorFillFollowsForeground"), false);
    settings.sync();
  }
  MainWindow window; show_window(window);
  auto& doc = MainWindowTestAccess::document(window);
  auto* canvas = require_canvas(window);
  require_action(window, "toolPolygonAction")->trigger();
  QApplication::processEvents();
  canvas->set_snap_enabled(false);
  auto* sides = field<QSpinBox>(window, "polygonSidesSpin");
  auto* radius = field<QSpinBox>(window, "polygonCornerRadiusSpin");
  auto* properties_radius = field<QDoubleSpinBox>(window, "propertiesShapeRadiusSpin");
  if (sides == nullptr || radius == nullptr || properties_radius == nullptr) return;
  const auto params_of = [&](LayerId id) { return shape_content(doc, id).origination.front(); };
  // The straight run between the first corner's arc and the second's, as a share of a side.
  const auto straight_share = [&](LayerId id) {
    const auto& anchors = shape_content(doc, id).path.subpaths.front().anchors;
    auto sharp = params_of(id);
    sharp.polygon_corner_radius = 0.0;
    const auto corners = generate_live_shape_subpaths(sharp).front().anchors;
    const double side = std::hypot(corners[1].anchor_x - corners[0].anchor_x, corners[1].anchor_y - corners[0].anchor_y);
    return std::hypot(anchors[2].anchor_x - anchors[1].anchor_x, anchors[2].anchor_y - anchors[1].anchor_y) / side;
  };

  // The largest Radius the field takes, on a pentagon of radius 100: three quarters of the
  // inscribed circle's radius, not the circle.
  sides->setValue(5);
  radius->setValue(512);
  QApplication::processEvents();
  drag(*canvas, canvas->widget_position_for_document_point(QPoint(300, 300)),
       canvas->widget_position_for_document_point(QPoint(300, 200)));
  QApplication::processEvents();
  const auto drawn = doc.active_layer_id();
  CHECK(drawn.has_value());
  if (!drawn) return;
  const double limit = 75.0 * std::cos(std::numbers::pi / 5.0);
  CHECK(std::abs(live_polygon_edit_corner_radius_limit(params_of(*drawn)) - limit) < 1e-9);
  CHECK(std::abs(params_of(*drawn).polygon_corner_radius - limit) < 1e-9);
  CHECK(shape_content(doc, *drawn).path.subpaths.front().anchors.size() == 10);
  CHECK(std::abs(straight_share(*drawn) - 0.25) < 1e-9);
  {
    const auto image = capture_widget_artifact("issue_798_polygon_radius_limit", *canvas);
    save_image_artifact("issue_798_polygon_radius_limit",
                        image.copy(QRect(canvas->widget_position_for_document_point(QPoint(170, 170)),
                                         canvas->widget_position_for_document_point(QPoint(430, 430)))));
  }
  // The tool keeps the typed value for the next polygon; the field settles on what this one holds.
  CHECK(canvas->polygon_corner_radius() == 512);
  QMetaObject::invokeMethod(radius, "editingFinished", Qt::DirectConnection);
  CHECK(radius->value() == static_cast<int>(std::lround(limit)));
  CHECK(canvas->polygon_corner_radius() == 512);

  // The options bar on the selected polygon: a small radius is taken as typed, a large one stops.
  radius->setValue(20);
  CHECK(params_of(*drawn).polygon_corner_radius == 20.0);
  radius->setValue(300);
  CHECK(std::abs(params_of(*drawn).polygon_corner_radius - limit) < 1e-9);
  // The Properties panel.
  properties_radius->setValue(12.0);
  CHECK(params_of(*drawn).polygon_corner_radius == 12.0);
  properties_radius->setValue(4000.0);
  CHECK(std::abs(params_of(*drawn).polygon_corner_radius - limit) < 1e-9);
  CHECK(std::abs(straight_share(*drawn) - 0.25) < 1e-9);
  // Shape Appearance.
  radius->setValue(10);
  CHECK(params_of(*drawn).polygon_corner_radius == 10.0);
  when_dialog_visible(QStringLiteral("shapeAppearanceDialog"), [&](QDialog& dialog) {
    auto* corner = field<QDoubleSpinBox>(dialog, "shapePolygonCornerRadiusSpin");
    CHECK(corner->value() == 10.0);
    corner->setValue(5000.0);
    CHECK(process_events_until([&] { return std::abs(params_of(*drawn).polygon_corner_radius - limit) < 1e-9; }));
    dialog.accept();
  });
  MainWindowTestAccess::edit_active_shape_appearance(window);
  CHECK(process_events_until([&] { return !require_canvas(window)->processing_operation_active(); }));
  CHECK(std::abs(params_of(*drawn).polygon_corner_radius - limit) < 1e-9);

  // A polygon that already stores a radius past the limit (an older document, a Photoshop
  // file): a hexagon about (540, 300) whose radius, 5000, rounds it into its inscribed circle.
  LiveShapeParams stored;
  stored.kind = LiveShapeKind::Polygon;
  stored.left = 440; stored.top = 200; stored.right = 640; stored.bottom = 400;
  stored.polygon_sides = 6;
  stored.polygon_angle = -std::numbers::pi / 2.0;
  stored.polygon_corner_radius = 5000.0;
  populate_live_shape_box_corners(stored);
  auto content = shape_content(doc, *drawn);
  content.path.subpaths = generate_live_shape_subpaths(stored);
  content.origination = {stored};
  Layer old_layer(doc.allocate_layer_id(), "Stored radius", PixelBuffer());
  old_layer.set_vector_shape(content);
  old_layer.metadata()[kLayerMetadataVectorShape] = "1";
  update_vector_shape_raster(old_layer, Rect::from_size(doc.width(), doc.height()), nullptr);
  const auto old_id = old_layer.id();
  doc.add_layer(std::move(old_layer));
  canvas->document_changed();
  QApplication::processEvents();
  const auto stored_path = shape_content(doc, old_id).path;
  // Its arcs meet: no straight part, as before this limit existed.
  CHECK(stored_path.subpaths.front().anchors.size() == 12 && straight_share(old_id) < 1e-6);
  const auto depth = MainWindowTestAccess::active_session_undo_depth(window);
  select_batch_layers(window, {old_id});
  QApplication::processEvents();
  // Selected, the bar shows the radius it is drawn with (its inscribed circle's, 86.6 px;
  // GitHub #834), and it is not edited.
  CHECK(radius->value() == 87 && sides->value() == 6);
  CHECK(shape_content(doc, old_id).path == stored_path && params_of(old_id).polygon_corner_radius == 5000.0);
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth);
  CHECK(process_events_until([&] { return !canvas->processing_operation_active(); }));
  // It still draws as the circle it was (the hexagon's inscribed circle, radius 86.6): toward
  // a corner it is filled 83 px from the center and empty at 88, where a radius held to the
  // limit would still reach (its arc's top is 90 px out).
  {
    const QColor fill(0xf2, 0xa3, 0x3a);
    const CanvasGrab grab(*canvas);
    CHECK(color_close(grab.pixel(QPoint(570, 330)), fill, 12));  // clear of the center point's disc
    CHECK(color_close(grab.pixel(QPoint(540, 300 - 83)), fill, 12));
    CHECK(color_close(grab.pixel(QPoint(540, 300 - 88)), QColor(Qt::white), 12));
  }
  save_widget_artifact("issue_798_polygon_stored_radius_stays", *canvas);
  // A PSD round trip gives the same outline back.
  {
    const auto reread = psd::DocumentIo::read(psd::DocumentIo::write_layered_rgb8(doc), {});
    const Layer* found = nullptr;
    for (const auto& layer : reread.layers())
      if (layer.name() == "Stored radius") found = &layer;
    CHECK(found != nullptr && found->vector_shape() != nullptr);
    if (found != nullptr && found->vector_shape() != nullptr) {
      const auto& anchors = found->vector_shape()->path.subpaths.front().anchors;
      const auto& want = stored_path.subpaths.front().anchors;
      CHECK(anchors.size() == want.size());
      for (std::size_t i = 0; i < std::min(anchors.size(), want.size()); ++i)
        CHECK(std::abs(anchors[i].anchor_x - want[i].anchor_x) < 1e-3 && std::abs(anchors[i].out_y - want[i].out_y) < 1e-3);
    }
  }
  // Another field's edit keeps the stored radius; an edit of the radius itself takes the limit.
  sides->setValue(8);
  CHECK(params_of(old_id).polygon_sides == 8 && params_of(old_id).polygon_corner_radius == 5000.0);
  CHECK(straight_share(old_id) < 1e-6);
  radius->setValue(400);
  CHECK(std::abs(params_of(old_id).polygon_corner_radius - (75.0 * std::cos(std::numbers::pi / 8.0))) < 1e-9);
  CHECK(std::abs(straight_share(old_id) - 0.25) < 1e-9);
}

// GitHub #643 follow-up: a polygon drawn with the Polygon tool (not built from parameters)
// opens Shape Appearance with its Polygon section, not the plain-path Shape picker, and so
// does the same layer after a PSD save and reopen.
void ui_shape_appearance_polygon_drawn_with_tool() {
  VectorSettingsGuard guard;
  SettingsValueRestorer saved_sides(QStringLiteral("tools/polygonSides"));
  SettingsValueRestorer saved_inset(QStringLiteral("tools/polygonStarInset"));
  MainWindow window; show_window(window);
  auto& doc = MainWindowTestAccess::document(window);
  auto* canvas = require_canvas(window);
  canvas->set_tool(CanvasTool::Polygon);
  auto* sides = window.findChild<QSpinBox*>(QStringLiteral("polygonSidesSpin"));
  auto* inset = window.findChild<QSpinBox*>(QStringLiteral("polygonStarInsetSpin"));
  CHECK(sides != nullptr && inset != nullptr);
  if (sides == nullptr || inset == nullptr) return;
  sides->setValue(6);
  inset->setValue(30);
  drag(*canvas, canvas->widget_position_for_document_point(QPoint(200, 200)),
       canvas->widget_position_for_document_point(QPoint(250, 150)));
  QApplication::processEvents();
  const auto id = doc.active_layer_id();
  CHECK(id.has_value());
  if (!id) return;
  CHECK(shape_content(doc, *id).origination.size() == 1);
  when_dialog_visible(QStringLiteral("shapeAppearanceDialog"), [&](QDialog& dialog) {
    CHECK(dialog.findChild<QWidget*>(QStringLiteral("shapePolygonGroup")) != nullptr);
    CHECK(dialog.findChild<QWidget*>(QStringLiteral("shapeGeometryCustomShapeCombo")) == nullptr);
    CHECK(field<QSpinBox>(dialog, "shapePolygonSidesSpin")->value() == 6);
    CHECK(field<QSpinBox>(dialog, "shapePolygonStarInsetSpin")->value() == 30);
    dialog.reject();
  });
  MainWindowTestAccess::edit_active_shape_appearance(window);

  const auto reread = psd::DocumentIo::read(psd::DocumentIo::write_layered_rgb8(doc), {});
  const Layer* reopened = nullptr;
  for (const auto& layer : reread.layers())
    if (layer.vector_shape() != nullptr) reopened = &layer;
  CHECK(reopened != nullptr);
  if (reopened == nullptr) return;
  const auto settings = shape_appearance_settings(*reopened);
  CHECK(appearance_has_editable_polygon(settings));
  CHECK(!settings.path_box.has_value());
  CHECK(settings.geometry && settings.geometry->polygon_sides == 6 && settings.geometry->polygon_star_inset == 30);
}

// GitHub #820: a star's Inner radius and the Left / Right curve of its sides. They are
// generator values for every point alike, typed in the Properties panel and in Shape
// Appearance (the Polygon bar has no room, and no canvas handle edits them). A Properties
// edit while the Polygon tool is active is also the tool's setting, so the next star is drawn
// with it and the values come back after a restart. A plain polygon keeps the values with
// the rows disabled. The star reopens from a PSD with the same values.
void ui_star_inner_radius_and_curves_edit_in_properties_and_shape_appearance() {
  VectorSettingsGuard guard;
  SettingsValueRestorer saved_sides(QStringLiteral("tools/polygonSides"));
  SettingsValueRestorer saved_inset(QStringLiteral("tools/polygonStarInset"));
  SettingsValueRestorer saved_radius(QStringLiteral("tools/polygonCornerRadius"));
  SettingsValueRestorer saved_inner(QStringLiteral("tools/polygonInnerRadius"));
  SettingsValueRestorer saved_left(QStringLiteral("tools/polygonLeftCurve"));
  SettingsValueRestorer saved_right(QStringLiteral("tools/polygonRightCurve"));
  {
    auto settings = app_settings();
    for (const char* key : {"tools/polygonSides", "tools/polygonStarInset", "tools/polygonCornerRadius",
                            "tools/polygonInnerRadius", "tools/polygonLeftCurve", "tools/polygonRightCurve"})
      settings.remove(QLatin1String(key));
    settings.sync();
  }
  {
    MainWindow window; show_window(window);
    MainWindowTestAccess::show_panel(window, QStringLiteral("propertiesDock"));
    auto& doc = MainWindowTestAccess::document(window);
    auto* canvas = require_canvas(window);
    require_action(window, "toolPolygonAction")->trigger();
    QApplication::processEvents();
    auto* bar_sides = window.findChild<QSpinBox*>(QStringLiteral("polygonSidesSpin"));
    auto* bar_inset = window.findChild<QSpinBox*>(QStringLiteral("polygonStarInsetSpin"));
    CHECK(bar_sides != nullptr && bar_inset != nullptr);
    if (bar_sides == nullptr || bar_inset == nullptr) return;
    bar_sides->setValue(12);
    bar_inset->setValue(55);
    CHECK(canvas->polygon_inner_radius() == 0 && canvas->polygon_left_curve() == 0 &&
          canvas->polygon_right_curve() == 0);
    drag(*canvas, canvas->widget_position_for_document_point(QPoint(350, 270)),
         canvas->widget_position_for_document_point(QPoint(350, 50)));
    QApplication::processEvents();
    const auto drawn = doc.active_layer_id();
    CHECK(drawn.has_value());
    if (!drawn) return;
    CHECK(shape_content(doc, *drawn).origination.size() == 1);
    if (shape_content(doc, *drawn).origination.size() != 1) return;
    const auto params = [&]() -> const LiveShapeParams& { return shape_content(doc, *drawn).origination.front(); };
    const auto knots = [&]() -> const std::vector<PathAnchor>& {
      return shape_content(doc, *drawn).path.subpaths.front().anchors;
    };
    const auto has_in = [](const PathAnchor& a) { return a.in_x != a.anchor_x || a.in_y != a.anchor_y; };
    const auto has_out = [](const PathAnchor& a) { return a.out_x != a.anchor_x || a.out_y != a.anchor_y; };
    CHECK(knots().size() == 24);
    const auto sharp_path = shape_content(doc, *drawn).path;
    // The canvas and the Properties panel, for the issue's screenshots.
    const auto save_shots = [&](const char* canvas_name, const char* panel_name) {
      QApplication::processEvents();
      save_widget_artifact(canvas_name, *canvas);
      if (auto* panel = window.findChild<QWidget*>(QStringLiteral("propertiesPanel")); panel != nullptr)
        save_widget_artifact(panel_name, *panel);
    };

    auto* inner = window.findChild<QDoubleSpinBox*>(QStringLiteral("propertiesPolygonInnerRadiusSpin"));
    auto* left = window.findChild<QSpinBox*>(QStringLiteral("propertiesPolygonLeftCurveSpin"));
    auto* right = window.findChild<QSpinBox*>(QStringLiteral("propertiesPolygonRightCurveSpin"));
    auto* inner_row = window.findChild<QWidget*>(QStringLiteral("propertiesPolygonInnerRadiusRow"));
    auto* curve_row = window.findChild<QWidget*>(QStringLiteral("propertiesPolygonCurveRow"));
    CHECK(inner != nullptr && left != nullptr && right != nullptr && inner_row != nullptr && curve_row != nullptr);
    if (inner == nullptr || left == nullptr || right == nullptr || inner_row == nullptr || curve_row == nullptr) return;
    CHECK(!inner_row->isHidden() && inner_row->isEnabled() && !curve_row->isHidden() && curve_row->isEnabled());
    CHECK(inner->value() == 0.0 && left->value() == 0 && right->value() == 0);
    CHECK(left->minimum() == -200 && left->maximum() == 200 && right->minimum() == -200 && right->maximum() == 200);
    // The Polygon bar keeps its three fields: the new values have none there.
    CHECK(window.findChild<QWidget*>(QStringLiteral("polygonInnerRadiusSpin")) == nullptr);

    // Inner radius: every indent becomes an arc; one undo step; the tool keeps the value.
    const auto undo_before = MainWindowTestAccess::active_session_undo_depth(window);
    inner->setValue(10.0);
    QApplication::processEvents();
    CHECK(params().polygon_inner_radius == 10.0);
    CHECK(knots().size() == 36);
    CHECK(canvas->polygon_inner_radius() == 10);
    CHECK(MainWindowTestAccess::active_session_undo_depth(window) == undo_before + 1);
    save_shots("issue_820_inner_radius_canvas", "issue_820_inner_radius_properties");
    // A value past what the indents allow settles on the limit, in the shape and the field.
    inner->setValue(5000.0);
    QApplication::processEvents();
    const double inner_limit = live_polygon_edit_inner_radius_limit(params());
    CHECK(inner_limit > 10.0 && std::abs(params().polygon_inner_radius - inner_limit) < 1e-9);
    CHECK(std::abs(inner->value() - inner_limit) < 0.06);
    inner->setValue(0.0);
    QApplication::processEvents();
    CHECK(shape_content(doc, *drawn).path == sharp_path);  // at 0 the star is the one it was

    // Equal curves: petals. Each point keeps its place and both of its sides bow.
    left->setValue(60);
    right->setValue(60);
    QApplication::processEvents();
    CHECK(params().polygon_left_curve == 60 && params().polygon_right_curve == 60);
    CHECK(canvas->polygon_left_curve() == 60 && canvas->polygon_right_curve() == 60);
    CHECK(knots().size() == 24 && has_in(knots().front()) && has_out(knots().front()));
    save_shots("issue_820_petals_canvas", "issue_820_petals_properties");
    // One curve alone: a pinwheel. The other side of every point is a straight line again.
    left->setValue(0);
    right->setValue(80);
    QApplication::processEvents();
    CHECK(params().polygon_left_curve == 0 && params().polygon_right_curve == 80);
    CHECK(knots().size() == 24 && !has_in(knots().front()) && has_out(knots().front()));
    save_shots("issue_820_pinwheel_canvas", "issue_820_pinwheel_properties");

    // A plain polygon has no indents and no points with two sides: the rows wait, the values stay.
    bar_inset->setValue(0);
    QApplication::processEvents();
    CHECK(params().polygon_star_inset == 0 && params().polygon_right_curve == 80);
    CHECK(knots().size() == 12 && !has_out(knots().front()));
    CHECK(!inner_row->isHidden() && !inner_row->isEnabled() && !curve_row->isEnabled());
    bar_inset->setValue(55);
    QApplication::processEvents();
    CHECK(inner_row->isEnabled() && curve_row->isEnabled());
    CHECK(knots().size() == 24 && has_out(knots().front()));

    // Shape Appearance: the same three values in its Polygon section; OK is one undo step,
    // and the dialog edits the shape, never the tool's settings.
    const auto before = MainWindowTestAccess::active_session_undo_depth(window);
    when_dialog_visible(QStringLiteral("shapeAppearanceDialog"), [&](QDialog& dialog) {
      auto* dialog_inner = field<QDoubleSpinBox>(dialog, "shapePolygonInnerRadiusSpin");
      auto* dialog_left = field<QSpinBox>(dialog, "shapePolygonLeftCurveSpin");
      auto* dialog_right = field<QSpinBox>(dialog, "shapePolygonRightCurveSpin");
      auto* dialog_inset = field<QSpinBox>(dialog, "shapePolygonStarInsetSpin");
      CHECK(inside(dialog_inner, "shapePolygonGroup") && inside(dialog_left, "shapePolygonGroup") &&
            inside(dialog_right, "shapePolygonGroup"));
      CHECK(dialog_inner->value() == 0.0 && dialog_left->value() == 0 && dialog_right->value() == 80);
      CHECK(dialog_inner->isEnabled() && dialog_left->isEnabled() && dialog_right->isEnabled());
      dialog_inset->setValue(0);
      CHECK(!dialog_inner->isEnabled() && !dialog_left->isEnabled() && !dialog_right->isEnabled());
      dialog_inset->setValue(55);
      CHECK(dialog_inner->isEnabled() && dialog_left->isEnabled() && dialog_right->isEnabled());
      dialog_left->setValue(40);
      dialog_right->setValue(40);
      // Bowed sides leave the indents less room: 3 px is under the limit and is stored as typed.
      dialog_inner->setValue(3.0);
      CHECK(process_events_until([&] {
        return params().polygon_left_curve == 40 && params().polygon_right_curve == 40 &&
               params().polygon_inner_radius == 3.0;
      }));
      CHECK(process_events_until([&] { return !require_canvas(window)->processing_operation_active(); }));
      save_widget_artifact("issue_820_shape_appearance_star_fields", dialog);
      dialog.accept();
    });
    MainWindowTestAccess::edit_active_shape_appearance(window);
    CHECK(process_events_until([&] { return !require_canvas(window)->processing_operation_active(); }));
    CHECK(params().polygon_left_curve == 40 && params().polygon_right_curve == 40);
    CHECK(params().polygon_inner_radius == 3.0 && params().polygon_star_inset == 55);
    CHECK(knots().size() == 36);
    CHECK(MainWindowTestAccess::active_session_undo_depth(window) == before + 1);
    CHECK(canvas->polygon_left_curve() == 0 && canvas->polygon_right_curve() == 80 &&
          canvas->polygon_inner_radius() == 0);
    save_shots("issue_820_petals_inner_radius_canvas", "issue_820_petals_inner_radius_properties");

    // The next star is drawn with the tool's values.
    left->setValue(25);
    QApplication::processEvents();
    CHECK(canvas->polygon_left_curve() == 25);
    drag(*canvas, canvas->widget_position_for_document_point(QPoint(640, 420)),
         canvas->widget_position_for_document_point(QPoint(640, 360)));
    QApplication::processEvents();
    const auto second = doc.active_layer_id();
    CHECK(second.has_value() && second != drawn);
    if (!second || second == drawn) return;
    CHECK(shape_content(doc, *second).origination.size() == 1);
    if (shape_content(doc, *second).origination.size() != 1) return;
    const auto& next = shape_content(doc, *second).origination.front();
    CHECK(next.polygon_sides == 12 && next.polygon_star_inset == 55);
    CHECK(next.polygon_left_curve == 25 && next.polygon_right_curve == 80 && next.polygon_inner_radius == 0.0);
    MainWindowTestAccess::save_tool_settings(window);
    CHECK(app_settings().value(QStringLiteral("tools/polygonLeftCurve")).toInt() == 25);
    CHECK(app_settings().value(QStringLiteral("tools/polygonRightCurve")).toInt() == 80);
    CHECK(app_settings().value(QStringLiteral("tools/polygonInnerRadius")).toInt() == 0);

    // Both stars reopen from a PSD as live stars with their values.
    const auto reread = psd::DocumentIo::read(psd::DocumentIo::write_layered_rgb8(doc), {});
    std::vector<const Layer*> reopened;
    for (const auto& layer : reread.layers())
      if (layer.vector_shape() != nullptr) reopened.push_back(&layer);
    CHECK(reopened.size() == 2);
    if (reopened.size() != 2) return;
    for (const auto* layer : reopened) {
      CHECK(layer->vector_shape()->origination.size() == 1);
      if (layer->vector_shape()->origination.size() != 1) continue;
      const auto& found = layer->vector_shape()->origination.front();
      const auto& written = layer->name() == std::as_const(doc).find_layer(*drawn)->name() ? params() : next;
      CHECK(found.kind == LiveShapeKind::Polygon && found.polygon_sides == 12 && found.polygon_star_inset == 55);
      CHECK(found.polygon_left_curve == written.polygon_left_curve &&
            found.polygon_right_curve == written.polygon_right_curve &&
            found.polygon_inner_radius == written.polygon_inner_radius);
    }
  }
  // A new window starts with the kept values.
  MainWindow again; show_window(again);
  CHECK(require_canvas(again)->polygon_left_curve() == 25 && require_canvas(again)->polygon_right_curve() == 80 &&
        require_canvas(again)->polygon_inner_radius() == 0);
}

// GitHub #643 follow-up 2: philipzae's route. A fresh document, the Polygon tool on its
// default settings, a drag that turns the polygon while it grows, then a Ctrl+drag (the
// shape tool's temporary Path Select) that moves it: the polygon stays live and Shape
// Appearance still shows its Polygon section, at the moved position. A star moved with a
// nudge stays live too; a point edit still ends it.
void ui_shape_appearance_polygon_moved_after_drawing() {
  VectorSettingsGuard guard;
  SettingsValueRestorer saved_sides(QStringLiteral("tools/polygonSides"));
  SettingsValueRestorer saved_inset(QStringLiteral("tools/polygonStarInset"));
  {
    auto settings = app_settings();
    settings.remove(QStringLiteral("tools/polygonSides"));
    settings.remove(QStringLiteral("tools/polygonStarInset"));
    settings.sync();
  }
  MainWindow window; show_window(window);
  auto& doc = MainWindowTestAccess::document(window);
  auto* canvas = require_canvas(window);
  canvas->set_tool(CanvasTool::Polygon);
  canvas->setFocus();
  const int sides = canvas->polygon_sides();
  // Center (200, 200); the cursor sweeps round while it moves out, turning the polygon.
  drag_document_path(*canvas, {QPoint(200, 200), QPoint(230, 215), QPoint(250, 240), QPoint(255, 265)}, 4);
  QApplication::processEvents();
  const auto id = doc.active_layer_id();
  CHECK(id.has_value());
  if (!id) return;
  const auto drawn = shape_appearance_settings(*std::as_const(doc).find_layer(*id));
  CHECK(appearance_has_editable_polygon(drawn));
  if (!drawn.geometry) return;

  // Ctrl+drag inside the polygon moves it by (30, -20).
  drag(*canvas, canvas->widget_position_for_document_point(QPoint(200, 200)),
       canvas->widget_position_for_document_point(QPoint(230, 180)), Qt::ControlModifier);
  QApplication::processEvents();
  const auto& moved_content = shape_content(doc, *id);
  CHECK(std::abs(moved_content.path.subpaths.front().anchors.front().anchor_x -
                 generate_live_shape_subpaths(*drawn.geometry).front().anchors.front().anchor_x - 30.0) < 0.5);
  // Shape Appearance from the moved polygon: the Polygon section, no Shape picker.
  bool has_polygon_section = false, has_shape_picker = true;
  int dialog_sides = 0;
  when_dialog_visible(QStringLiteral("shapeAppearanceDialog"), [&](QDialog& dialog) {
    save_widget_artifact("ui_shape_appearance_polygon_moved_after_drawing", dialog);
    has_polygon_section = dialog.findChild<QWidget*>(QStringLiteral("shapePolygonGroup")) != nullptr;
    has_shape_picker = dialog.findChild<QWidget*>(QStringLiteral("shapeGeometryCustomShapeCombo")) != nullptr;
    if (auto* spin = dialog.findChild<QSpinBox*>(QStringLiteral("shapePolygonSidesSpin"))) dialog_sides = spin->value();
    dialog.reject();
  });
  MainWindowTestAccess::edit_active_shape_appearance(window);
  CHECK(has_polygon_section);
  CHECK(!has_shape_picker);
  CHECK(dialog_sides == sides);
  const auto moved = shape_appearance_settings(*std::as_const(doc).find_layer(*id));
  CHECK(appearance_has_editable_polygon(moved));
  CHECK(!moved.path_box.has_value());
  CHECK(moved.geometry && std::abs(moved.geometry->left - drawn.geometry->left - 30.0) < 0.5 &&
        std::abs(moved.geometry->top - drawn.geometry->top + 20.0) < 0.5);

  // A star, moved with an arrow-key nudge under Path Select.
  auto* inset = window.findChild<QSpinBox*>(QStringLiteral("polygonStarInsetSpin"));
  CHECK(inset != nullptr);
  if (inset == nullptr) return;
  inset->setValue(40);
  drag(*canvas, canvas->widget_position_for_document_point(QPoint(450, 220)),
       canvas->widget_position_for_document_point(QPoint(500, 250)));
  QApplication::processEvents();
  const auto star_id = doc.active_layer_id();
  CHECK(star_id.has_value() && star_id != id);
  if (!star_id || star_id == id) return;
  const auto star = shape_appearance_settings(*std::as_const(doc).find_layer(*star_id));
  CHECK(appearance_has_editable_polygon(star) && star.geometry->polygon_star_inset == 40);
  canvas->set_tool(CanvasTool::PathSelect);
  drag(*canvas, canvas->widget_position_for_document_point(QPoint(450, 220)),
       canvas->widget_position_for_document_point(QPoint(450, 220)));
  QApplication::processEvents();
  CHECK(canvas->path_edit_has_selection());
  send_key(*canvas, Qt::Key_Right);
  QApplication::processEvents();
  const auto nudged = shape_appearance_settings(*std::as_const(doc).find_layer(*star_id));
  CHECK(appearance_has_editable_polygon(nudged));
  CHECK(nudged.geometry && std::abs(nudged.geometry->left - star.geometry->left - 1.0) < 0.01 &&
        nudged.geometry->polygon_star_inset == 40);

  // A point edit (Direct Select drags one corner) ends the live polygon, as before.
  const auto corner = shape_content(doc, *star_id).path.subpaths.front().anchors.front();
  canvas->set_tool(CanvasTool::DirectSelect);
  drag(*canvas, canvas->widget_position_for_document_point(
                    QPoint(static_cast<int>(std::lround(corner.anchor_x)), static_cast<int>(std::lround(corner.anchor_y)))),
       canvas->widget_position_for_document_point(QPoint(static_cast<int>(std::lround(corner.anchor_x)) + 15,
                                                         static_cast<int>(std::lround(corner.anchor_y)) + 25)));
  QApplication::processEvents();
  CHECK(!appearance_has_editable_polygon(shape_appearance_settings(*std::as_const(doc).find_layer(*star_id))));
}

// GitHub #644 follow-up: a custom shape stamped with the Custom Shape tool opens Shape
// Appearance with that shape chosen in the picker; a pick there is shown next time (and undo
// brings back the stamped one); once the outline is no longer that shape (a point edit) the
// picker opens empty.
void ui_shape_appearance_picker_shows_stamped_shape() {
  VectorSettingsGuard guard;
  SettingsValueRestorer saved_shape(QStringLiteral("tools/customShapeId"));
  MainWindow window; show_window(window);
  auto& doc = MainWindowTestAccess::document(window);
  auto* canvas = require_canvas(window);
  canvas->set_tool(CanvasTool::CustomShape);
  auto* tool_combo = window.findChild<QComboBox*>(QStringLiteral("customShapeCombo"));
  CHECK(tool_combo != nullptr);
  if (tool_combo == nullptr) return;
  const auto heart = QStringLiteral("shape.builtin.heart");
  CHECK(tool_combo->findData(heart) >= 0);
  tool_combo->setCurrentIndex(tool_combo->findData(heart));
  QApplication::processEvents();
  drag(*canvas, canvas->widget_position_for_document_point(QPoint(100, 100)),
       canvas->widget_position_for_document_point(QPoint(220, 190)));
  QApplication::processEvents();
  const auto id = doc.active_layer_id();
  CHECK(id.has_value());
  if (!id) return;
  CHECK(shape_content(doc, *id).library_shape_id == heart.toStdString());

  QString picked;
  when_dialog_visible(QStringLiteral("shapeAppearanceDialog"), [&](QDialog& dialog) {
    auto* combo = field<QComboBox>(dialog, "shapeGeometryCustomShapeCombo");
    CHECK(combo->currentData().toString() == heart);
    save_widget_artifact("ui_shape_appearance_picker_shows_stamped_shape", dialog);
    for (int index = 0; index < combo->count() && picked.isEmpty(); ++index)
      if (combo->itemData(index).toString() != heart) picked = combo->itemData(index).toString();
    combo->setCurrentIndex(combo->findData(picked));
    CHECK(process_events_until([&] { return !require_canvas(window)->processing_operation_active(); }));
    dialog.accept();
  });
  MainWindowTestAccess::edit_active_shape_appearance(window);
  CHECK(shape_content(doc, *id).library_shape_id == picked.toStdString());
  const auto picker_shows = [&](const QString& expected) {
    when_dialog_visible(QStringLiteral("shapeAppearanceDialog"), [&](QDialog& dialog) {
      auto* combo = field<QComboBox>(dialog, "shapeGeometryCustomShapeCombo");
      CHECK(expected.isEmpty() ? combo->currentIndex() == -1 : combo->currentData().toString() == expected);
      dialog.reject();
    });
    MainWindowTestAccess::edit_active_shape_appearance(window);
  };
  picker_shows(picked);
  MainWindowTestAccess::undo(window);
  CHECK(shape_content(doc, *id).library_shape_id == heart.toStdString());
  picker_shows(heart);

  // A point edit clears the id; an outline changed some other way no longer matches it.
  auto edited = shape_content(doc, *id);
  auto copy = edited;
  drop_live_shape_origination(copy, {copy.path.subpaths.front().shape_group});
  CHECK(copy.library_shape_id.empty());
  auto& anchor = edited.path.subpaths.front().anchors.front();
  anchor.anchor_x += 9.0;
  anchor.in_x += 9.0;
  anchor.out_x += 9.0;
  doc.find_layer(*id)->set_vector_shape(std::move(edited));
  picker_shows(QString());
}

// GitHub #641: a rectangle's four corner radii are their own Radius section under Geometry,
// labeled Top left: and so on, with their link; every left-column section starts its
// fields at the same x.
void ui_shape_appearance_radius_section_layout() {
  VectorSettingsGuard guard;
  MainWindow window; show_window(window);
  auto& doc = MainWindowTestAccess::document(window);
  const auto id = doc.allocate_layer_id();
  doc.add_layer(rectangle(id, 40, 120, {6, 6, 6, 6}, {30, 120, 200}));
  select_batch_layers(window, {id});
  when_dialog_visible(QStringLiteral("shapeAppearanceDialog"), [&](QDialog& dialog) {
    auto* radius_group = dialog.findChild<QGroupBox*>(QStringLiteral("shapeRadiusGroup"));
    CHECK(radius_group != nullptr);
    for (const char* name : {"shapeGeometryRadiusTopLeftSpin", "shapeGeometryRadiusTopRightSpin",
                             "shapeGeometryRadiusBottomRightSpin", "shapeGeometryRadiusBottomLeftSpin",
                             "shapeGeometryRadiusLinkButton"}) {
      auto* widget = field<QWidget>(dialog, name);
      CHECK(inside(widget, "shapeRadiusGroup") && !inside(widget, "shapeGeometryGroup"));
    }
    QStringList labels;
    for (auto* label : radius_group->findChildren<QLabel*>()) labels.append(label->text());
    for (const char* text : {"Top left:", "Top right:", "Bottom right:", "Bottom left:"})
      CHECK(labels.contains(QLatin1String(text)));
    CHECK(dialog_y(dialog, "shapeRadiusGroup") > dialog_y(dialog, "shapeGeometryGroup"));
    CHECK(field<QToolButton>(dialog, "shapeGeometryRadiusLinkButton")->isChecked());
    // One field column: Fill, Geometry, Radius and Edge fields start at the same x.
    const auto x = [&](const char* name) { return field<QWidget>(dialog, name)->mapTo(&dialog, QPoint(0, 0)).x(); };
    const int column = x("shapeGeometryXSpin");
    CHECK(x("shapeGeometryRadiusTopLeftSpin") == column);
    CHECK(x("shapeFeatherSpin") == column);
    CHECK(x("shapeFillKindCombo") == column);
    CHECK(x("shapeDensitySlider") == column);
    // And the brackets share their column, after the fields (GitHub #723).
    CHECK(x("shapeGeometryLinkButton") == x("shapeGeometryRadiusLinkButton"));
    CHECK(x("shapeGeometryLinkButton") > x("shapeGeometryWidthSpinIncreaseButton"));
    CHECK(x("shapeGeometryRadiusLinkButton") > x("shapeGeometryRadiusTopLeftSpinIncreaseButton"));
    field<QDoubleSpinBox>(dialog, "shapeGeometryRadiusTopRightSpin")->setValue(14);
    CHECK(process_events_until([&] { return !require_canvas(window)->processing_operation_active(); }));
    save_widget_artifact("ui_shape_appearance_radius_section", dialog);
    dialog.accept();
  });
  MainWindowTestAccess::edit_active_shape_appearance(window);
  for (const auto radius : shape_content(doc, id).origination.front().corner_radii) CHECK(radius == 14);
}

// GitHub #622 follow-up 2: Weight is a Geometry row after End Y for one line; with several
// lines selected a Geometry section holds Weight alone above Arrowheads, still applying to
// every line.
void ui_shape_appearance_line_weight_in_geometry() {
  VectorSettingsGuard guard;
  MainWindow window; show_window(window);
  auto& doc = MainWindowTestAccess::document(window);
  const auto first = doc.allocate_layer_id(), second = doc.allocate_layer_id();
  doc.add_layer(line_layer(first, 10, false, true));
  doc.add_layer(line_layer(second, 4, true, true));
  select_batch_layers(window, {first});
  when_dialog_visible(QStringLiteral("shapeAppearanceDialog"), [&](QDialog& dialog) {
    auto* weight = field<QDoubleSpinBox>(dialog, "shapeGeometryLineWeightSpin");
    CHECK(inside(weight, "shapeGeometryGroup") && !inside(weight, "shapeArrowheadsGroup"));
    CHECK(dialog_y(dialog, "shapeGeometryLineWeightSpin") > dialog_y(dialog, "shapeGeometryLineEndYSpin"));
    CHECK(dialog_y(dialog, "shapeArrowheadsGroup") > dialog_y(dialog, "shapeGeometryLineWeightSpin"));
    CHECK(field<QWidget>(dialog, "shapeGeometryLineStartXSpin")->mapTo(&dialog, QPoint(0, 0)).x() ==
          weight->mapTo(&dialog, QPoint(0, 0)).x());
    save_widget_artifact("ui_shape_appearance_line_weight_in_geometry", dialog);
    dialog.reject();
  });
  MainWindowTestAccess::edit_active_shape_appearance(window);
  CHECK(process_events_until([&] { return !require_canvas(window)->processing_operation_active(); }));

  select_batch_layers(window, {first, second});
  const auto before = MainWindowTestAccess::active_session_undo_depth(window);
  when_dialog_visible(QStringLiteral("shapeAppearanceDialog"), [&](QDialog& dialog) {
    auto* weight = field<QDoubleSpinBox>(dialog, "shapeGeometryLineWeightSpin");
    CHECK(inside(weight, "shapeGeometryGroup"));
    CHECK(dialog.findChild<QWidget*>(QStringLiteral("shapeGeometryLineStartXSpin")) == nullptr);
    CHECK(dialog_y(dialog, "shapeArrowheadsGroup") > dialog_y(dialog, "shapeGeometryGroup"));
    CHECK(weight->property("appearanceMixed").toBool());
    weight->setValue(6);
    CHECK(process_events_until([&] {
      return line_params(doc, first).line_weight == 6 && line_params(doc, second).line_weight == 6;
    }));
    save_widget_artifact("ui_shape_appearance_line_weight_multiple", dialog);
    dialog.accept();
  });
  MainWindowTestAccess::edit_active_shape_appearance(window);
  CHECK(line_params(doc, first).line_weight == 6 && line_params(doc, second).line_weight == 6);
  // Each line's heads keep their own proportions.
  CHECK(line_params(doc, first).arrow_width == 30 && line_params(doc, second).arrow_width == 30);
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == before + 1);
}

// Rows of `image` in column x, from y0 to y1, that are not the white canvas.
int inked_rows(const QImage& image, int x, int y0, int y1) {
  int count = 0;
  for (int y = std::max(0, y0); y <= std::min(image.height() - 1, y1); ++y) {
    const QColor color = image.pixelColor(x, y);
    if (color.red() < 200 || color.green() < 200 || color.blue() < 200) ++count;
  }
  return count;
}

const VectorStroke& stroke_of(const Document& doc, LayerId id) {
  return std::as_const(doc).find_layer(id)->vector_shape()->stroke;
}

// local-051: a line is a filled outline as wide as its Weight, so an Inside stroke (the
// default of the other shapes) only recolours it. A line drawn with the Line tool gets a
// Center stroke, the drag preview shows the same band, the options bar's Stroke width then
// changes the line's thickness, and a saved stroke preset's own alignment is kept.
void ui_line_tool_new_line_stroke_is_centered() {
  SettingsValueRestorer arrow_start_setting(QStringLiteral("tools/lineArrowStart"));
  SettingsValueRestorer arrow_end_setting(QStringLiteral("tools/lineArrowEnd"));
  SettingsValueRestorer saved_presets{QString::fromLatin1(kStrokeStylePresetsKey)};
  save_stroke_style_presets({StrokeStylePreset{QStringLiteral("Outside solid"), VectorStrokeAlignment::Outside,
                                               VectorStrokeCap::Butt, VectorStrokeJoin::Miter, {}, 0.0},
                             StrokeStylePreset{QStringLiteral("Inside solid"), VectorStrokeAlignment::Inside,
                                               VectorStrokeCap::Butt, VectorStrokeJoin::Miter, {}, 0.0}});
  VectorSettingsGuard guard;
  MainWindow window; show_window(window);
  auto* canvas = require_canvas(window);
  auto& doc = MainWindowTestAccess::document(window);
  require_action_by_text(window, QStringLiteral("Line"))->trigger();
  QApplication::processEvents();
  canvas->setFocus(Qt::MouseFocusReason);
  canvas->set_snap_enabled(false);
  auto* weight = field<QDoubleSpinBox>(window, "vectorLineWeightSpin");
  auto* stroke_width = field<QDoubleSpinBox>(window, "vectorStrokeWidthSpin");
  auto* dashes = field<QComboBox>(window, "vectorStrokeDashCombo");
  for (const char* name : {"lineArrowStartButton", "lineArrowEndButton"}) {
    auto* button = field<QPushButton>(window, name);
    if (button->isChecked()) button->click();
  }
  weight->setValue(4.0);
  QMetaObject::invokeMethod(weight, "editingFinished", Qt::DirectConnection);
  auto& fill = MainWindowTestAccess::current_vector_fill(window);
  fill.kind = VectorFillKind::Solid; fill.color = {30, 60, 200};
  auto& paint = MainWindowTestAccess::current_vector_stroke_paint(window);
  paint.kind = VectorFillKind::Solid; paint.color = {220, 40, 40};
  stroke_width->setValue(24.0);
  QApplication::processEvents();

  const auto widget = [&](int x, int y) { return canvas->widget_position_for_document_point(QPoint(x, y)); };
  const auto band_at_middle = [&] {
    const auto image = canvas->grab().toImage();
    const auto middle = widget(220, 120);
    const int reach = static_cast<int>(std::ceil(60.0 * canvas->zoom()));
    return inked_rows(image, middle.x(), middle.y() - reach, middle.y() + reach);
  };
  // Mid-drag: the preview band.
  send_mouse(*canvas, QEvent::MouseButtonPress, widget(80, 120), Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseMove, widget(360, 120), Qt::NoButton, Qt::LeftButton);
  QApplication::processEvents();
  const int preview_band = band_at_middle();
  send_mouse(*canvas, QEvent::MouseButtonRelease, widget(360, 120), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(doc.active_layer_id().has_value());
  const auto line = *doc.active_layer_id();
  CHECK(process_events_until([&] { return !canvas->processing_operation_active(); }));
  const int committed_band = band_at_middle();
  {
    // For the review: the line as drawn, Weight 4 px with a 24 px stroke.
    const auto zoom = canvas->zoom();
    canvas->zoom_to_document_rect(QRect(40, 60, 360, 120));
    QApplication::processEvents();
    save_widget_artifact("ui_local_051_line_stroke_24", *canvas);
    patchy::psd::DocumentIo::write_layered_rgb8_file(
        doc, std::filesystem::path("test-artifacts") / "ui_local_051_line_center_stroke.psd");
    canvas->set_zoom(zoom);
    QApplication::processEvents();
  }
  CHECK(stroke_of(doc, line).enabled && stroke_of(doc, line).width == 24.0);
  CHECK(stroke_of(doc, line).alignment == VectorStrokeAlignment::Center);
  // Weight 4 plus 12 px of stroke on each side, in the preview and on the layer.
  const double expected_band = 28.0 * canvas->zoom();
  CHECK(std::abs(committed_band - expected_band) <= 2.0);
  CHECK(std::abs(preview_band - committed_band) <= 2);
  CHECK(std::abs(std::as_const(doc).find_layer(line)->bounds().height - 28) <= 2);

  // The options bar's Stroke width changes the selected line's thickness.
  stroke_width->setValue(40.0);
  CHECK(process_events_until([&] { return stroke_of(doc, line).width == 40.0; }));
  CHECK(process_events_until([&] { return !canvas->processing_operation_active(); }));
  CHECK(std::abs(std::as_const(doc).find_layer(line)->bounds().height - 44) <= 2);
  CHECK(stroke_of(doc, line).alignment == VectorStrokeAlignment::Center);

  // Saved and reopened, the stroke is still centered.
  {
    const auto reopened = patchy::psd::DocumentIo::read(patchy::psd::DocumentIo::write_layered_rgb8(doc, {}));
    const auto* content = reopened.layers().back().vector_shape();
    CHECK(content != nullptr && content->stroke.alignment == VectorStrokeAlignment::Center);
    CHECK(content != nullptr && content->stroke.width == 40.0);
  }

  // The other shapes keep Inside.
  require_action(window, "toolRectAction")->trigger();
  QApplication::processEvents();
  drag(*canvas, widget(500, 300), widget(700, 420));
  QApplication::processEvents();
  const auto box = *doc.active_layer_id();
  CHECK(box != line && stroke_of(doc, box).alignment == VectorStrokeAlignment::Inside);

  // A saved preset is the user's own choice of alignment: the next line takes it as it is.
  require_action_by_text(window, QStringLiteral("Line"))->trigger();
  QApplication::processEvents();
  for (const auto& [name, alignment] : {std::pair{"Outside solid", VectorStrokeAlignment::Outside},
                                        std::pair{"Inside solid", VectorStrokeAlignment::Inside}}) {
    const int row = dashes->findText(QLatin1String(name));
    CHECK(row >= 0);
    dashes->setCurrentIndex(row);
    QApplication::processEvents();
    const int y = alignment == VectorStrokeAlignment::Outside ? 520 : 620;
    drag(*canvas, widget(80, y), widget(360, y));
    QApplication::processEvents();
    const auto drawn = *doc.active_layer_id();
    const auto* shape = std::as_const(doc).find_layer(drawn)->vector_shape();
    CHECK(shape != nullptr && shape->origination.size() == 1 &&
          shape->origination.front().kind == LiveShapeKind::Line);
    CHECK(stroke_of(doc, drawn).alignment == alignment);
  }
  // That last line's stroke is Inside: a width change from the options bar says why the
  // line does not get thicker.
  const auto inside_line = *doc.active_layer_id();
  stroke_width->setValue(30.0);
  CHECK(process_events_until([&] { return stroke_of(doc, inside_line).width == 30.0; }));
  CHECK(window.statusBar()->currentMessage().contains(QStringLiteral("Inside")));
  CHECK(window.statusBar()->currentMessage().contains(QStringLiteral("Weight")));
}

// GitHub #813: a new arrowhead is 400% of the line's Weight wide and 500% long (it was 500%
// and 1000%), on a line drawn with a head and on a head switched on later. A size a line
// already stores is kept: through a head switched off and on and a PSD save, and a weight
// change scales the line's own proportions. The artifacts are the issue shots: arrowed
// lines at Weight 1, 4, 10 and 30 px.
void ui_line_tool_new_arrowheads_default_size() {
  SettingsValueRestorer arrow_start_setting(QStringLiteral("tools/lineArrowStart"));
  SettingsValueRestorer arrow_end_setting(QStringLiteral("tools/lineArrowEnd"));
  VectorSettingsGuard guard;
  MainWindow window; show_window(window);
  auto* canvas = require_canvas(window);
  auto& doc = MainWindowTestAccess::document(window);
  CHECK(!doc.layers().empty());
  if (doc.layers().empty()) return;
  const auto base = doc.layers().front().id();
  require_action_by_text(window, QStringLiteral("Line"))->trigger();
  QApplication::processEvents();
  canvas->setFocus(Qt::MouseFocusReason);
  canvas->set_snap_enabled(false);
  auto* weight = field<QDoubleSpinBox>(window, "vectorLineWeightSpin");
  auto* arrow_start = field<QPushButton>(window, "lineArrowStartButton");
  auto* arrow_end = field<QPushButton>(window, "lineArrowEndButton");
  if (arrow_start->isChecked()) arrow_start->click();
  if (!arrow_end->isChecked()) arrow_end->click();
  auto& fill = MainWindowTestAccess::current_vector_fill(window);
  fill.kind = VectorFillKind::Solid; fill.color = {0, 0, 0};
  field<QDoubleSpinBox>(window, "vectorStrokeWidthSpin")->setValue(0.0);  // no stroke
  QApplication::processEvents();
  const auto widget = [&](int x, int y) { return canvas->widget_position_for_document_point(QPoint(x, y)); };
  const auto settle = [&] { return process_events_until([&] { return !canvas->processing_operation_active(); }); };
  CHECK(kLineArrowDefaultWidthPercent == 400.0 && kLineArrowDefaultLengthPercent == 500.0);

  struct Drawn {
    double weight;
    int y;
    LayerId id;
  };
  std::vector<Drawn> lines{{1.0, 60, 0}, {4.0, 110, 0}, {10.0, 180, 0}, {30.0, 300, 0}};
  for (auto& line : lines) {
    // With a line selected the Weight field edits that line, so each one is drawn from
    // another layer.
    select_batch_layers(window, {base});
    weight->setValue(line.weight);
    QMetaObject::invokeMethod(weight, "editingFinished", Qt::DirectConnection);
    drag(*canvas, widget(80, line.y), widget(420, line.y));
    CHECK(settle());
    CHECK(doc.active_layer_id().has_value() && *doc.active_layer_id() != base);
    line.id = *doc.active_layer_id();
    const auto& params = line_params(doc, line.id);
    CHECK(params.line_weight == line.weight && params.arrow_end && !params.arrow_start);
    CHECK(std::abs(params.arrow_width - line.weight * kLineArrowDefaultWidthPercent / 100.0) < 1e-9);
    CHECK(std::abs(params.arrow_length - line.weight * kLineArrowDefaultLengthPercent / 100.0) < 1e-9);
    const auto bounds = std::as_const(doc).find_layer(line.id)->bounds();
    std::printf("  weight %g px: head %g x %g px, layer %d x %d px\n", line.weight, params.arrow_width,
                params.arrow_length, bounds.width, bounds.height);
    // The head is wider than the shaft it ends, also on a 1 px line.
    CHECK(bounds.height > static_cast<int>(line.weight));
  }
  {
    // For the review: the four lines, and the 1 px line's head close up. Another tool, so no
    // line shows its end points.
    select_batch_layers(window, {base});
    require_action(window, "toolPickAction")->trigger();
    QApplication::processEvents();
    const auto zoom = canvas->zoom();
    canvas->zoom_to_document_rect(QRect(40, 20, 440, 370));
    QApplication::processEvents();
    save_widget_artifact("issue_813_line_arrowheads_by_weight", *canvas);
    canvas->zoom_to_document_rect(QRect(396, 52, 32, 16));
    QApplication::processEvents();
    save_widget_artifact("issue_813_line_arrowhead_weight_1", *canvas);
    canvas->set_zoom(zoom);
    require_action_by_text(window, QStringLiteral("Line"))->trigger();
    QApplication::processEvents();
  }

  // A head switched on later gets the same size.
  select_batch_layers(window, {base});
  const auto bare = doc.allocate_layer_id(), stored = doc.allocate_layer_id();
  doc.add_layer(line_layer(bare, 4, false, false));
  select_batch_layers(window, {bare});
  CHECK(!arrow_end->isChecked() && line_params(doc, bare).arrow_width == 0);
  arrow_end->click();
  CHECK(line_params(doc, bare).arrow_end);
  CHECK(std::abs(line_params(doc, bare).arrow_width - 4 * kLineArrowDefaultWidthPercent / 100.0) < 1e-9);
  CHECK(std::abs(line_params(doc, bare).arrow_length - 4 * kLineArrowDefaultLengthPercent / 100.0) < 1e-9);

  // A line that stores a head size (the old 500% by 1000%: 20 by 40 px at Weight 4) keeps it.
  doc.add_layer(line_layer(stored, 4, false, true));
  CHECK(line_params(doc, stored).arrow_width == 20 && line_params(doc, stored).arrow_length == 40);
  select_batch_layers(window, {stored});
  CHECK(arrow_end->isChecked());
  arrow_end->click();
  CHECK(!line_params(doc, stored).arrow_end);
  arrow_end->click();
  CHECK(line_params(doc, stored).arrow_end);
  CHECK(line_params(doc, stored).arrow_width == 20 && line_params(doc, stored).arrow_length == 40);
  {
    const auto reopened = patchy::psd::DocumentIo::read(patchy::psd::DocumentIo::write_layered_rgb8(doc, {}));
    const auto found = std::find_if(reopened.layers().begin(), reopened.layers().end(), [&](const auto& layer) {
      return layer.name() == "Line " + std::to_string(stored);
    });
    CHECK(found != reopened.layers().end() && found->vector_shape() && found->vector_shape()->origination.size() == 1);
    if (found != reopened.layers().end() && found->vector_shape() && !found->vector_shape()->origination.empty()) {
      const auto& saved = found->vector_shape()->origination.front();
      CHECK(saved.arrow_end && saved.arrow_width == 20 && saved.arrow_length == 40);
      // The reopened line shows its own 500% and 1000%, not the defaults.
      CHECK(std::abs(line_arrow_width_percent(saved) - 500.0) < 1e-9);
      CHECK(std::abs(line_arrow_length_percent(saved) - 1000.0) < 1e-9);
    }
  }
  weight->setValue(8);
  QMetaObject::invokeMethod(weight, "editingFinished", Qt::DirectConnection);
  CHECK(line_params(doc, stored).line_weight == 8);
  CHECK(line_params(doc, stored).arrow_width == 40 && line_params(doc, stored).arrow_length == 80);
}

Layer stroked_line_layer(LayerId id, const Document& doc, double x1, double x2, double y, double weight,
                         bool arrow_end, double stroke_width, VectorStrokeAlignment alignment) {
  Layer layer(id, "Line " + std::to_string(id), PixelBuffer());
  LiveShapeParams params;
  params.kind = LiveShapeKind::Line;
  params.line_start_x = x1; params.line_start_y = y;
  params.line_end_x = x2; params.line_end_y = y;
  params.line_weight = weight; params.arrow_end = arrow_end;
  give_stored_line_heads(params);
  params.index = static_cast<int>(id);
  VectorShapeContent content;
  content.path.subpaths = generate_live_shape_subpaths(params);
  if (const auto bounds = content.path.bounds()) {
    params.left = bounds->left; params.top = bounds->top; params.right = bounds->right; params.bottom = bounds->bottom;
  }
  content.origination.push_back(params);
  content.fill.kind = VectorFillKind::Solid; content.fill.color = {30, 60, 200};
  content.stroke.enabled = stroke_width > 0.0;
  content.stroke.width = stroke_width > 0.0 ? stroke_width : 3.0;
  content.stroke.alignment = alignment;
  content.stroke.content.kind = VectorFillKind::Solid; content.stroke.content.color = {220, 40, 40};
  layer.set_vector_shape(std::move(content));
  layer.metadata()[kLayerMetadataVectorShape] = "1";
  update_vector_shape_raster(layer, Rect::from_size(doc.width(), doc.height()), nullptr);
  return layer;
}

// local-051: an Inside stroke on a line stays within the line's Weight, so the Stroke width
// never makes the line thicker. Shape Appearance says so under the Align row while that is
// the case, and showing or hiding the note moves nothing in the dialog.
void ui_shape_appearance_inside_stroke_hint_on_lines() {
  VectorSettingsGuard guard;
  MainWindow window; show_window(window);
  auto* canvas = require_canvas(window);
  auto& doc = MainWindowTestAccess::document(window);
  const auto id = doc.allocate_layer_id(), box = doc.allocate_layer_id();
  doc.add_layer(stroked_line_layer(id, doc, 80, 480, 160, 4, false, 24, VectorStrokeAlignment::Inside));
  doc.add_layer(rectangle(box, 80, 160, {0, 0, 0, 0}, {40, 120, 60}));
  select_batch_layers(window, {id});
  const auto rendered_height = [&] { return std::as_const(doc).find_layer(id)->bounds().height; };
  CHECK(rendered_height() <= 5);  // the 24 px stroke only recolours the 4 px line
  when_dialog_visible(QStringLiteral("shapeAppearanceDialog"), [&](QDialog& dialog) {
    QApplication::processEvents();
    save_widget_artifact("ui_local_051_inside_stroke_hint", dialog);
    auto* hint = dialog.findChild<QLabel*>(QStringLiteral("shapeStrokeInsideLineHint"));
    CHECK(hint != nullptr);
    if (hint == nullptr) { dialog.reject(); return; }
    auto* align = field<QComboBox>(dialog, "shapeStrokeAlignCombo");
    auto* width = field<QDoubleSpinBox>(dialog, "shapeStrokeWidthSpin");
    auto* caps = field<QComboBox>(dialog, "shapeStrokeCapCombo");
    CHECK(align->currentData().toInt() == static_cast<int>(VectorStrokeAlignment::Inside));
    CHECK(hint->isVisible());
    CHECK(hint->text() == QStringLiteral("Inside keeps the stroke within the line's Weight. Choose Center or "
                                         "Outside to make the line thicker."));
    // Under the Align row, above Caps, inside the Stroke column, every line of it shown.
    const auto top = [&](QWidget* w) { return w->mapTo(&dialog, QPoint(0, 0)).y(); };
    CHECK(top(hint) >= top(align) + align->height());
    CHECK(top(hint) + hint->height() <= top(caps));
    CHECK(hint->width() > 0 && hint->height() >= hint->heightForWidth(hint->width()));
    CHECK(hint->mapTo(&dialog, QPoint(hint->width(), 0)).x() <= dialog.width());
    // The dialog and its page keep their size whether the note shows or not: hidden, its
    // height stays as room under the Stroke section, and the rows below Align close up.
    auto* right_column = field<QWidget>(dialog, "shapeAppearanceRightColumn");
    auto* scroll = dialog.findChild<QScrollArea*>();
    CHECK(scroll != nullptr && scroll->widget() != nullptr);
    const auto page_state = [&] {
      QApplication::processEvents();
      return std::tuple{dialog.size(), right_column->minimumSizeHint().height(), scroll->widget()->height(),
                        scroll->verticalScrollBar()->isVisible()};
    };
    const auto size = dialog.size();
    const auto with_note = page_state();
    const int caps_top = top(caps);
    align->setCurrentIndex(align->findData(static_cast<int>(VectorStrokeAlignment::Center)));
    QApplication::processEvents();
    CHECK(!hint->isVisible());
    CHECK(page_state() == with_note);
    CHECK(top(caps) < caps_top);
    // Center shows the stroke: the line is 4 + 24 px thick in the preview.
    CHECK(process_events_until([&] { return std::abs(rendered_height() - 28) <= 2; }));
    align->setCurrentIndex(align->findData(static_cast<int>(VectorStrokeAlignment::Outside)));
    QApplication::processEvents();
    CHECK(!hint->isVisible());
    align->setCurrentIndex(align->findData(static_cast<int>(VectorStrokeAlignment::Inside)));
    QApplication::processEvents();
    CHECK(hint->isVisible());
    CHECK(page_state() == with_note && top(caps) == caps_top);
    // No stroke, nothing to explain.
    width->setValue(0.0);
    QApplication::processEvents();
    CHECK(!hint->isVisible());
    width->setValue(24.0);
    QApplication::processEvents();
    CHECK(hint->isVisible());
    // Reset gives a line the stroke a new line gets: centered, so no note.
    field<QPushButton>(dialog, "shapeAppearanceResetButton")->click();
    QApplication::processEvents();
    CHECK(align->currentData().toInt() == static_cast<int>(VectorStrokeAlignment::Center));
    CHECK(!hint->isVisible());
    CHECK(page_state() == with_note);
    // With a gradient stroke the Stroke column is the tall one (the dialog grows for its
    // rows): the note still comes and goes without changing the dialog.
    width->setValue(24.0);
    auto* paint = field<QComboBox>(dialog, "shapeStrokePaintCombo");
    paint->setCurrentIndex(paint->findData(static_cast<int>(VectorFillKind::Gradient)));
    QApplication::processEvents();
    const auto gradient_without_note = page_state();
    CHECK(std::get<0>(gradient_without_note).height() >= size.height());
    align->setCurrentIndex(align->findData(static_cast<int>(VectorStrokeAlignment::Inside)));
    QApplication::processEvents();
    CHECK(hint->isVisible());
    CHECK(hint->height() >= hint->heightForWidth(hint->width()));
    CHECK(page_state() == gradient_without_note);
    align->setCurrentIndex(align->findData(static_cast<int>(VectorStrokeAlignment::Outside)));
    QApplication::processEvents();
    CHECK(!hint->isVisible() && page_state() == gradient_without_note);
    CHECK(process_events_until([&] { return !canvas->processing_operation_active(); }));
    dialog.reject();
  });
  MainWindowTestAccess::edit_active_shape_appearance(window);
  CHECK(process_events_until([&] { return !canvas->processing_operation_active(); }));
  CHECK(stroke_of(doc, id).alignment == VectorStrokeAlignment::Inside && rendered_height() <= 5);

  // A rectangle's Inside stroke shows, so its dialog has no such note, and its Reset keeps Inside.
  select_batch_layers(window, {box});
  when_dialog_visible(QStringLiteral("shapeAppearanceDialog"), [&](QDialog& dialog) {
    CHECK(dialog.findChild<QLabel*>(QStringLiteral("shapeStrokeInsideLineHint")) == nullptr);
    field<QPushButton>(dialog, "shapeAppearanceResetButton")->click();
    QApplication::processEvents();
    CHECK(field<QComboBox>(dialog, "shapeStrokeAlignCombo")->currentData().toInt() ==
          static_cast<int>(VectorStrokeAlignment::Inside));
    CHECK(process_events_until([&] { return !canvas->processing_operation_active(); }));
    dialog.reject();
  });
  MainWindowTestAccess::edit_active_shape_appearance(window);
  CHECK(process_events_until([&] { return !canvas->processing_operation_active(); }));
}

// The note under Density names what shows over the canvas: the stroke's color while the
// stroke draws (Density then spreads the stroke's paint and washes it over the fill, as
// Photoshop does), the fill otherwise. It follows the stroke's width and opacity as they
// change, hides at 100%, and the dialog keeps its size through all of it.
void ui_shape_appearance_density_note_names_what_spreads() {
  VectorSettingsGuard guard;
  MainWindow window; show_window(window);
  auto* canvas = require_canvas(window);
  auto& doc = MainWindowTestAccess::document(window);
  const auto id = doc.allocate_layer_id();
  {
    auto& layer = doc.add_layer(rectangle(id, 80, 160, {0, 0, 0, 0}, {40, 160, 70}));
    auto content = *std::as_const(layer).vector_shape();
    content.stroke.width = 8.0;
    content.stroke.content.kind = VectorFillKind::Solid;
    content.stroke.content.color = {200, 40, 40};
    content.density = 128;
    layer.set_vector_shape(std::move(content));
    update_vector_shape_raster(layer, Rect::from_size(doc.width(), doc.height()), nullptr);
  }
  select_batch_layers(window, {id});
  const QString fill_wording = QStringLiteral("Below 100% the fill also shows over the whole canvas, as in Photoshop.");
  const QString stroke_wording = QStringLiteral(
      "Below 100% the stroke's color also shows over the whole canvas and over the fill, as in Photoshop.");
  when_dialog_visible(QStringLiteral("shapeAppearanceDialog"), [&](QDialog& dialog) {
    QApplication::processEvents();
    auto* note = dialog.findChild<QLabel*>(QStringLiteral("shapeDensityNote"));
    CHECK(note != nullptr);
    if (note == nullptr) { dialog.reject(); return; }
    auto* density = field<QSpinBox>(dialog, "shapeDensitySpin");
    auto* width = field<QDoubleSpinBox>(dialog, "shapeStrokeWidthSpin");
    auto* opacity = field<QSpinBox>(dialog, "shapeStrokeOpacitySpin");
    auto* scroll = dialog.findChild<QScrollArea*>();
    CHECK(scroll != nullptr && scroll->widget() != nullptr);
    const auto page_state = [&] {
      QApplication::processEvents();
      return std::tuple{dialog.size(), scroll->widget()->height(), scroll->verticalScrollBar()->isVisible()};
    };
    const auto fits = [&] { return note->height() >= note->heightForWidth(note->width()); };
    CHECK(density->value() == 50);
    // The stroke draws: its color is what spreads.
    CHECK(note->isVisible() && note->text() == stroke_wording && fits());
    const auto with_stroke = page_state();
    save_widget_artifact("ui_shape_density_note_stroke_on", dialog);
    // Stroke off (width 0): the fill spreads.
    width->setValue(0.0);
    CHECK(page_state() == with_stroke);
    CHECK(note->isVisible() && note->text() == fill_wording && fits());
    save_widget_artifact("ui_shape_density_note_stroke_off", dialog);
    width->setValue(8.0);
    CHECK(page_state() == with_stroke && note->text() == stroke_wording);
    // A stroke at 0% opacity draws nothing either.
    opacity->setValue(0);
    QApplication::processEvents();
    CHECK(note->text() == fill_wording);
    opacity->setValue(100);
    QApplication::processEvents();
    CHECK(note->text() == stroke_wording && page_state() == with_stroke);
    // At 100% there is nothing to explain; the note's room stays.
    density->setValue(100);
    CHECK(page_state() == with_stroke);
    CHECK(!note->isVisible());
    density->setValue(50);
    CHECK(page_state() == with_stroke);
    CHECK(note->isVisible() && note->text() == stroke_wording);
    CHECK(process_events_until([&] { return !canvas->processing_operation_active(); }));
    dialog.reject();
  });
  MainWindowTestAccess::edit_active_shape_appearance(window);
  CHECK(process_events_until([&] { return !canvas->processing_operation_active(); }));
}

// local-051: arrowhead Width and Length reach 100000% of the weight (a head up to 30000 px),
// so a thin line can carry a large head; the fields step by a tenth of their size, the head
// saves and reopens, and several lines still take the percent each of its own weight.
void ui_shape_appearance_arrowheads_grow_large() {
  SettingsValueRestorer arrow_start_setting(QStringLiteral("tools/lineArrowStart"));
  SettingsValueRestorer arrow_end_setting(QStringLiteral("tools/lineArrowEnd"));
  VectorSettingsGuard guard;
  MainWindow window; show_window(window);
  auto* canvas = require_canvas(window);
  auto& doc = MainWindowTestAccess::document(window);
  const auto id = doc.allocate_layer_id(), second = doc.allocate_layer_id();
  doc.add_layer(stroked_line_layer(id, doc, 100, 900, 300, 4, true, 0, VectorStrokeAlignment::Center));
  doc.add_layer(stroked_line_layer(second, doc, 100, 900, 650, 10, true, 0, VectorStrokeAlignment::Center));
  select_batch_layers(window, {id});
  const auto before = MainWindowTestAccess::active_session_undo_depth(window);
  int width_maximum = 0, length_maximum = 0, width_shown = 0, length_shown = 0;
  int stepped_up = 0, stepped_small = 0, scrubbed = 0;
  const int scrub_travel = QApplication::startDragDistance() + 5;
  bool adaptive = false;
  when_dialog_visible(QStringLiteral("shapeAppearanceDialog"), [&](QDialog& dialog) {
    auto* width = field<QSpinBox>(dialog, "shapeArrowWidthSpin");
    auto* length = field<QSpinBox>(dialog, "shapeArrowLengthSpin");
    width_maximum = width->maximum();
    length_maximum = length->maximum();
    adaptive = width->stepType() == QAbstractSpinBox::AdaptiveDecimalStepType &&
               length->stepType() == QAbstractSpinBox::AdaptiveDecimalStepType;
    // One step from 50% is 1%, from 7900% it is 100%.
    width->setValue(50);
    width->stepBy(1);
    stepped_small = width->value();
    width->setValue(7900);
    width->stepBy(1);
    stepped_up = width->value();
    // A drag on the Width label scrubs by that step too: 100% a pixel from 8000%.
    for (auto* label : dialog.findChildren<QLabel*>()) {
      if (label->text() != QStringLiteral("Width:") || !inside(label, "shapeArrowheadsGroup")) continue;
      const auto origin = label->rect().center();
      send_mouse(*label, QEvent::MouseButtonPress, origin, Qt::LeftButton, Qt::LeftButton);
      send_mouse(*label, QEvent::MouseMove, origin + QPoint(scrub_travel, 0), Qt::NoButton, Qt::LeftButton);
      send_mouse(*label, QEvent::MouseButtonRelease, origin + QPoint(scrub_travel, 0), Qt::LeftButton, Qt::NoButton);
      QApplication::processEvents();
      scrubbed = width->value();
    }
    width->setValue(8000);
    // 8000% and 12000% of 4 px: a head 320 px wide and 480 px long.
    length->setValue(12000);
    width_shown = width->value();
    length_shown = length->value();
    QApplication::processEvents();
    (void)process_events_until([&] { return !canvas->processing_operation_active(); });
    save_widget_artifact("ui_local_051_arrowhead_dialog", dialog);
    dialog.accept();
  });
  MainWindowTestAccess::edit_active_shape_appearance(window);
  (void)process_events_until([&] { return !canvas->processing_operation_active(); });
  {
    // For the review: the 4 px line and its head.
    canvas->zoom_to_document_rect(QRect(60, 20, 900, 560));
    QApplication::processEvents();
    save_widget_artifact("ui_local_051_arrowhead_canvas", *canvas);
    patchy::psd::DocumentIo::write_layered_rgb8_file(
        doc, std::filesystem::path("test-artifacts") / "ui_local_051_large_arrowhead.psd");
  }
  CHECK(width_maximum == 100000 && length_maximum == 100000);
  CHECK(adaptive && stepped_small == 51 && stepped_up == 8000);
  CHECK(scrubbed == 8000 + scrub_travel * 100);
  CHECK(width_shown == 8000 && length_shown == 12000);
  CHECK(line_params(doc, id).arrow_width == 320 && line_params(doc, id).arrow_length == 480);
  CHECK(line_params(doc, id).line_weight == 4);
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == before + 1);
  const auto bounds = std::as_const(doc).find_layer(id)->vector_shape()->path.bounds();
  CHECK(bounds && std::abs(bounds->bottom - bounds->top - 320.0) < 1e-6);
  CHECK(std::abs(std::as_const(doc).find_layer(id)->bounds().height - 320) <= 2);

  // Saved and reopened: the head sizes are pixels in the file, and the line is still live.
  {
    const auto reopened = patchy::psd::DocumentIo::read(patchy::psd::DocumentIo::write_layered_rgb8(doc, {}));
    const auto found = std::find_if(reopened.layers().begin(), reopened.layers().end(),
                                    [&](const auto& layer) { return layer.name() == "Line " + std::to_string(id); });
    CHECK(found != reopened.layers().end() && found->vector_shape() && found->vector_shape()->origination.size() == 1);
    const auto* content = found->vector_shape();
    const auto live = resolve_live_shape_group(content->path, content->origination, content->origination.front().index);
    CHECK(live.has_value() && live->arrow_width == 320 && live->arrow_length == 480);
    CHECK(live.has_value() && live->arrow_width_unit_pixels && live->arrow_length_unit_pixels);
  }
  // The dialog opens on the stored size, past the old 1000% and 5000% ceilings.
  when_dialog_visible(QStringLiteral("shapeAppearanceDialog"), [&](QDialog& dialog) {
    width_shown = field<QSpinBox>(dialog, "shapeArrowWidthSpin")->value();
    length_shown = field<QSpinBox>(dialog, "shapeArrowLengthSpin")->value();
    dialog.reject();
  });
  MainWindowTestAccess::edit_active_shape_appearance(window);
  CHECK(width_shown == 8000 && length_shown == 12000);

  // Two lines: 20000% is 200 times each line's own weight.
  select_batch_layers(window, {id, second});
  when_dialog_visible(QStringLiteral("shapeAppearanceDialog"), [&](QDialog& dialog) {
    field<QSpinBox>(dialog, "shapeArrowWidthSpin")->setValue(20000);
    QApplication::processEvents();
    dialog.accept();
  });
  MainWindowTestAccess::edit_active_shape_appearance(window);
  CHECK(line_params(doc, id).arrow_width == 800 && line_params(doc, second).arrow_width == 2000);
  CHECK(line_params(doc, id).arrow_length == 480 && line_params(doc, second).arrow_length == 100);

  // One rule for every way in: a head is at most 30000 px, whatever the percent or weight.
  LiveShapeParams heavy = line_params(doc, second);
  heavy.line_weight = 1000.0;
  tie_line_arrowheads_to_weight(heavy, 10.0);
  CHECK(heavy.arrow_width == 30000.0 && heavy.arrow_length == 10000.0);
  CHECK(line_arrow_size_from_percent(4.0, 100000.0) == 4000.0);
  CHECK(line_arrow_size_from_percent(1000.0, 100000.0) == 30000.0);
  CHECK(line_arrow_size_from_percent(4.0, 5.0) == 0.4);  // percent floors at 10
  CHECK(line_arrow_size_from_percent(4.0, 200000.0) == 4000.0);
}

// Whether the layer's pixels are what its own vector content draws: the same bounds and bytes.
bool raster_matches_vector(const Document& doc, LayerId id) {
  const auto* layer = std::as_const(doc).find_layer(id);
  if (layer == nullptr || layer->vector_shape() == nullptr) return false;
  Layer fresh = *layer;
  update_vector_shape_raster(fresh, Rect::from_size(doc.width(), doc.height()), &doc.metadata().patterns);
  const auto& drawn = std::as_const(fresh);
  return layer->bounds() == drawn.bounds() && std::ranges::equal(layer->pixels().data(), drawn.pixels().data());
}

bool same_layer_content(const Layer& a, const Layer& b) {
  return a.bounds() == b.bounds() && std::ranges::equal(a.pixels().data(), b.pixels().data()) &&
         a.vector_shape() != nullptr && b.vector_shape() != nullptr &&
         shape_vector_appearance_equal(*a.vector_shape(), *b.vector_shape()) &&
         a.vector_shape()->path == b.vector_shape()->path;
}

// One frame strip for the review: the canvas as a repaint draws it from the layers the
// document holds at that moment, with a caption under each frame.
void save_frame_strip(const std::string& name, const std::vector<std::pair<QImage, QString>>& frames) {
  if (frames.empty()) return;
  constexpr int kWidth = 230, kCaption = 34, kGap = 6;
  const int frame_height = frames.front().first.height() * kWidth / std::max(1, frames.front().first.width());
  QImage sheet(static_cast<int>(frames.size()) * (kWidth + kGap) - kGap, frame_height + kCaption,
               QImage::Format_ARGB32_Premultiplied);
  sheet.fill(QColor(32, 33, 36));
  QPainter painter(&sheet);
  painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
  painter.setPen(QColor(230, 230, 230));
  int x = 0;
  for (const auto& [image, caption] : frames) {
    painter.drawImage(QRect(x, 0, kWidth, frame_height), image);
    painter.drawText(QRect(x, frame_height, kWidth, kCaption), Qt::AlignCenter | Qt::TextWordWrap, caption);
    x += kWidth + kGap;
  }
  painter.end();
  save_image_artifact(name, sheet);
}

// local-051 follow-up: while a value is scrubbed in Shape Appearance the canvas must only
// ever show finished renders, each newer than the last. The preview used to put the shape's
// new outline into the document at once with the pixels the layer had when the dialog
// opened, and to drop a finished render whenever a newer value was waiting, so a repaint
// during a scrub showed the arrow at its old size, then the new one, back and forth.
void ui_shape_appearance_preview_shows_only_finished_renders() {
  SettingsValueRestorer arrow_start_setting(QStringLiteral("tools/lineArrowStart"));
  SettingsValueRestorer arrow_end_setting(QStringLiteral("tools/lineArrowEnd"));
  VectorSettingsGuard guard;
  MainWindow window; show_window(window);
  auto* canvas = require_canvas(window);
  auto& doc = MainWindowTestAccess::document(window);
  const auto id = doc.allocate_layer_id(), box = doc.allocate_layer_id(), star = doc.allocate_layer_id();
  doc.add_layer(stroked_line_layer(id, doc, 200, 800, 380, 4, true, 6, VectorStrokeAlignment::Center));
  doc.add_layer(rectangle(box, 80, 160, {0, 0, 0, 0}, {40, 120, 60}));
  doc.add_layer(polygon_layer(star, 320, 5, 0));
  select_batch_layers(window, {id});
  canvas->zoom_to_document_rect(QRect(520, 190, 320, 380));
  QApplication::processEvents();
  const Layer opened = *std::as_const(doc).find_layer(id);
  CHECK(raster_matches_vector(doc, id) && raster_matches_vector(doc, box) && raster_matches_vector(doc, star));
  const auto layer_now = [&]() -> const Layer& { return *std::as_const(doc).find_layer(id); };
  const auto idle = [&] { return !canvas->processing_operation_active(); };

  std::vector<std::pair<QImage, QString>> frames;
  // What a repaint shows from the layers the document holds right now. No event runs here.
  const auto frame = [&](const QString& caption) {
    canvas->document_changed();
    frames.emplace_back(canvas->grab().toImage(), caption);
  };
  std::vector<int> between_heights, landed_heights;
  bool between_consistent = true, between_was_opened = false;
  int first_landed_height = 0;
  double first_landed_width = 0.0;
  bool first_landed_consistent = false;
  std::vector<int> scrubbed_values;
  std::vector<double> scrubbed_widths;
  const int drag_start = QApplication::startDragDistance();
  const auto before = MainWindowTestAccess::active_session_undo_depth(window);
  when_dialog_visible(QStringLiteral("shapeAppearanceDialog"), [&](QDialog& dialog) {
    auto* width = field<QSpinBox>(dialog, "shapeArrowWidthSpin");
    auto* length = field<QSpinBox>(dialog, "shapeArrowLengthSpin");
    // A real drag on the Width label: the field's values, and the head sizes the document
    // shows as each render lands, only go up.
    for (auto* label : dialog.findChildren<QLabel*>()) {
      if (label->text() != QStringLiteral("Width:") || !inside(label, "shapeArrowheadsGroup")) continue;
      const auto values = QObject::connect(width, &QSpinBox::valueChanged, &dialog,
                                           [&](int value) { scrubbed_values.push_back(value); });
      const auto origin = label->rect().center();
      send_mouse(*label, QEvent::MouseButtonPress, origin, Qt::LeftButton, Qt::LeftButton);
      for (int travel = 2; travel <= 12; travel += 2) {
        send_mouse(*label, QEvent::MouseMove, origin + QPoint(drag_start + travel, 0), Qt::NoButton, Qt::LeftButton);
        QApplication::processEvents();
        scrubbed_widths.push_back(line_params(doc, id).arrow_width);
        between_consistent = between_consistent && raster_matches_vector(doc, id);
      }
      send_mouse(*label, QEvent::MouseButtonRelease, origin + QPoint(drag_start + 12, 0), Qt::LeftButton, Qt::NoButton);
      QObject::disconnect(values);
      (void)process_events_until([&] { return idle() && line_params(doc, id).arrow_width == width->value() * 4 / 100.0; });
    }
    // A Length typed first, then Width scrubbed (Seth's order): 240 px long, 40 px wide.
    length->setValue(6000);
    width->setValue(1000);
    (void)process_events_until([&] {
      return idle() && line_params(doc, id).arrow_width == 40 && line_params(doc, id).arrow_length == 240 &&
             raster_matches_vector(doc, id);
    });
    frame(QStringLiteral("Width 1000%\nshown"));
    landed_heights.push_back(layer_now().bounds().height);
    int step = 0;
    for (const int percent : {2000, 3000, 4000, 5000, 6000}) {
      // A scrub step arrives; its render is now running on the worker.
      width->setValue(percent);
      between_consistent = between_consistent && raster_matches_vector(doc, id);
      between_was_opened = between_was_opened || layer_now().bounds() == opened.bounds();
      between_heights.push_back(layer_now().bounds().height);
      if (step < 3) frame(QStringLiteral("%1% asked,\nnot rendered yet").arg(percent));
      (void)process_events_until([&] {
        return idle() && line_params(doc, id).arrow_width == percent * 4 / 100 && raster_matches_vector(doc, id);
      });
      landed_heights.push_back(layer_now().bounds().height);
      if (step < 3) frame(QStringLiteral("Width %1%\nshown").arg(percent));
      ++step;
    }
    // Two steps before the first one's render lands: that render still shows, then the second.
    const auto held = layer_now().bounds();
    width->setValue(7000);
    width->setValue(8000);
    // The 7000% render finishes on its worker while no event runs here. One delivery of
    // the queued calls then lands it and starts 8000%, whose own landing cannot be in the
    // same delivery (Qt sends only what was posted before the call).
    for (int waited = 0; waited < 250 && layer_now().bounds() == held; ++waited) {
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
      QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
    }
    first_landed_height = layer_now().bounds().height;
    first_landed_width = line_params(doc, id).arrow_width;
    first_landed_consistent = raster_matches_vector(doc, id);
    (void)process_events_until([&] { return idle() && line_params(doc, id).arrow_width == 320; });
    dialog.accept();
  });
  MainWindowTestAccess::edit_active_shape_appearance(window);
  (void)process_events_until(idle);
  save_frame_strip("ui_local_051_scrub_frames", frames);

  // The label drag stepped the field evenly upward from 500% (10% a pixel there), and the
  // head the document showed never shrank on the way.
  CHECK(scrubbed_values.size() == 6);
  for (std::size_t step = 0; step < scrubbed_values.size(); ++step) {
    CHECK(scrubbed_values[step] == 500 + (drag_start + 2 * (static_cast<int>(step) + 1)) * 10);
  }
  CHECK(std::is_sorted(scrubbed_widths.begin(), scrubbed_widths.end()));
  // Between a step and its render the document held a finished render, never the pixels
  // from when the dialog opened, and its outline and pixels always agreed.
  CHECK(between_consistent);
  CHECK(!between_was_opened);
  // Each step in between showed the previous step's head; each landing showed its own,
  // larger one.
  CHECK(landed_heights.size() == 6 && between_heights.size() == 5);
  for (std::size_t step = 0; step < between_heights.size() && step + 1 < landed_heights.size(); ++step) {
    CHECK(between_heights[step] == landed_heights[step]);
    CHECK(landed_heights[step + 1] > landed_heights[step]);
  }
  // A finished render shows even while a newer value waits: 7000% (a 280 px head) landed
  // before 8000% did.
  CHECK(first_landed_width == 280 && first_landed_consistent);
  CHECK(first_landed_height > landed_heights.back());

  // OK committed the last value as one undo step, the same layer a single edit gives.
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == before + 1);
  CHECK(line_params(doc, id).arrow_width == 320 && line_params(doc, id).arrow_length == 240);
  CHECK(raster_matches_vector(doc, id));
  {
    Layer direct = opened;
    auto content = *std::as_const(direct).vector_shape();
    auto& params = content.origination.front();
    params.arrow_width = 320; params.arrow_length = 240;
    content.path.subpaths = generate_live_shape_subpaths(params);
    CHECK(content.path == layer_now().vector_shape()->path);
    direct.set_vector_shape(std::move(content));
    update_vector_shape_raster(direct, Rect::from_size(doc.width(), doc.height()), nullptr);
    CHECK(direct.bounds() == layer_now().bounds());
    CHECK(std::ranges::equal(std::as_const(direct).pixels().data(), layer_now().pixels().data()));
  }
  MainWindowTestAccess::undo(window);
  CHECK(same_layer_content(layer_now(), opened));

  // Preview off shows the layer as it was; on again shows the edit; Cancel restores it exactly.
  when_dialog_visible(QStringLiteral("shapeAppearanceDialog"), [&](QDialog& dialog) {
    auto* width = field<QSpinBox>(dialog, "shapeArrowWidthSpin");
    auto* preview = field<QCheckBox>(dialog, "shapeAppearancePreviewCheck");
    width->setValue(3000);
    CHECK(process_events_until([&] { return idle() && line_params(doc, id).arrow_width == 120; }));
    width->setValue(4000);  // still rendering when Preview goes off
    preview->setChecked(false);
    CHECK(same_layer_content(layer_now(), opened));
    CHECK(process_events_until(idle));
    QApplication::processEvents();
    CHECK(same_layer_content(layer_now(), opened));
    preview->setChecked(true);
    CHECK(process_events_until([&] {
      return idle() && line_params(doc, id).arrow_width == 160 && raster_matches_vector(doc, id);
    }));
    width->setValue(5000);
    dialog.reject();
  });
  MainWindowTestAccess::edit_active_shape_appearance(window);
  CHECK(process_events_until(idle));
  CHECK(same_layer_content(layer_now(), opened));
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == before);

  // The other live fields share the preview: Weight, Stroke width and an end point of a line,
  // a rectangle's radius, a polygon's sides. No step leaves outline and pixels apart.
  const auto steady = [&](LayerId target, const char* spin_name, const std::vector<double>& values) {
    select_batch_layers(window, {target});
    bool consistent = true;
    when_dialog_visible(QStringLiteral("shapeAppearanceDialog"), [&](QDialog& dialog) {
      auto* spin = dialog.findChild<QAbstractSpinBox*>(QLatin1String(spin_name));
      CHECK(spin != nullptr);
      for (const double value : values) {
        if (auto* decimal = qobject_cast<QDoubleSpinBox*>(spin)) decimal->setValue(value);
        else if (auto* whole = qobject_cast<QSpinBox*>(spin)) whole->setValue(static_cast<int>(value));
        consistent = consistent && raster_matches_vector(doc, target);
        // Let renders land for some steps and pile up for others.
        if (static_cast<int>(value) % 2 == 0) (void)process_events_until(idle);
        consistent = consistent && raster_matches_vector(doc, target);
      }
      (void)process_events_until(idle);
      dialog.accept();
    });
    MainWindowTestAccess::edit_active_shape_appearance(window);
    (void)process_events_until(idle);
    return consistent && raster_matches_vector(doc, target);
  };
  CHECK(steady(id, "shapeGeometryLineWeightSpin", {6, 9, 12, 15, 18}));
  CHECK(line_params(doc, id).line_weight == 18);
  CHECK(steady(id, "shapeStrokeWidthSpin", {8, 11, 14, 17, 20}));
  CHECK(std::as_const(doc).find_layer(id)->vector_shape()->stroke.width == 20);
  CHECK(steady(id, "shapeGeometryLineEndXSpin", {760, 721, 700, 663, 640}));
  CHECK(line_params(doc, id).line_end_x == 640);
  CHECK(steady(box, "shapeGeometryRadiusTopLeftSpin", {4, 9, 14, 19, 24}));
  CHECK(std::as_const(doc).find_layer(box)->vector_shape()->origination.front().corner_radii[0] == 24);
  CHECK(steady(star, "shapePolygonSidesSpin", {6, 7, 8, 9, 10}));
  CHECK(std::as_const(doc).find_layer(star)->vector_shape()->origination.front().polygon_sides == 10);

  // Dynamic Vector Preview at a high zoom draws the same finished states: after a scrub
  // settles, the sharp view shows the committed head, not the one the dialog opened with.
  // The probe is 150 px behind the tip and 30 px off the axis: inside the 90 px wide head
  // the line has now, outside the 18 px one the scrub ends on.
  select_batch_layers(window, {id});
  const auto tip = line_params(doc, id);
  CHECK(tip.arrow_width == 90 && tip.arrow_length == 180);
  const QPoint beside(static_cast<int>(tip.line_end_x) - 150, static_cast<int>(tip.line_end_y) - 30);
  canvas->set_vector_preview_enabled(true);
  canvas->zoom_to_document_rect(QRect(beside.x() - 20, beside.y() - 20, 40, 40));
  QApplication::processEvents();
  CHECK(canvas->zoom() >= 8.0);
  CHECK(process_events_until([&] { return canvas->render_settled(); }, 20000));
  // The middle of the document pixel: at this zoom the pixel grid runs along its edges.
  CHECK(!color_close(canvas_pixel_center(*canvas, beside), Qt::white, 8));
  bool sharp_consistent = true;
  when_dialog_visible(QStringLiteral("shapeAppearanceDialog"), [&](QDialog& dialog) {
    auto* width = field<QSpinBox>(dialog, "shapeArrowWidthSpin");
    for (const int percent : {300, 250, 200, 150, 100}) {
      width->setValue(percent);
      sharp_consistent = sharp_consistent && raster_matches_vector(doc, id);
      if (percent % 100 == 0) (void)process_events_until(idle);
    }
    (void)process_events_until(idle);
    dialog.accept();
  });
  MainWindowTestAccess::edit_active_shape_appearance(window);
  CHECK(sharp_consistent && raster_matches_vector(doc, id));
  CHECK(process_events_until([&] { return canvas->render_settled(); }, 20000));
  QApplication::processEvents();
  CHECK(line_params(doc, id).arrow_width == 18);
  save_widget_artifact("ui_local_051_scrub_sharp_view", *canvas);
  CHECK(color_close(canvas_pixel_center(*canvas, beside), Qt::white, 8));
  canvas->set_vector_preview_enabled(false);
}

// A label of the options bar (they show without their colon).
QLabel* options_bar_label(MainWindow& window, const QString& text) {
  for (auto* label : window.findChildren<QLabel*>()) {
    if (label->isVisible() && label->text() == text && label->property("optionLabel").toBool()) return label;
  }
  CHECK(false);
  return nullptr;
}

// GitHub #822: a scrub of the Line bar's Weight label changed the field at once, but the
// selected line kept its old thickness until the drag paused for a quarter second. Every
// value now shows on the line as it arrives, and the whole scrub is still one undo step.
void ui_options_bar_line_weight_scrub_updates_the_line_live() {
  SettingsValueRestorer arrow_start_setting(QStringLiteral("tools/lineArrowStart"));
  SettingsValueRestorer arrow_end_setting(QStringLiteral("tools/lineArrowEnd"));
  VectorSettingsGuard guard;
  MainWindow window; show_window(window);
  auto* canvas = require_canvas(window);
  auto& doc = MainWindowTestAccess::document(window);
  const auto id = doc.allocate_layer_id();
  const double y = doc.height() / 2.0;
  doc.add_layer(stroked_line_layer(id, doc, doc.width() * 0.25, doc.width() * 0.75, y, 4, false, 0,
                                   VectorStrokeAlignment::Center));
  require_action_by_text(window, QStringLiteral("Line"))->trigger();
  select_batch_layers(window, {id});
  canvas->zoom_to_document_rect(QRect(static_cast<int>(doc.width() * 0.2), static_cast<int>(y) - 90,
                                      static_cast<int>(doc.width() * 0.6), 180));
  QApplication::processEvents();
  auto* weight = field<QDoubleSpinBox>(window, "vectorLineWeightSpin");
  auto* label = options_bar_label(window, QStringLiteral("Weight"));
  if (weight == nullptr || label == nullptr) return;
  CHECK(weight->value() == 4);
  int finished = 0;
  QObject::connect(weight, &QAbstractSpinBox::editingFinished, weight, [&finished] { ++finished; });

  std::vector<std::pair<QImage, QString>> frames;
  // What a repaint shows from the layers the document holds right now.
  const auto frame = [&](const QString& what) {
    canvas->document_changed();
    frames.emplace_back(canvas->grab().toImage(),
                        QStringLiteral("%1\nWeight field %2, line %3 px")
                            .arg(what)
                            .arg(weight->value())
                            .arg(line_params(doc, id).line_weight));
  };
  const auto before = MainWindowTestAccess::active_session_undo_depth(window);
  const int drag_start = QApplication::startDragDistance();
  const auto origin = label->rect().center();
  std::vector<double> field_values, line_weights;
  std::vector<std::size_t> depths;
  QElapsedTimer scrub_timer;
  frame(QStringLiteral("before the scrub"));
  send_mouse(*label, QEvent::MouseButtonPress, origin, Qt::LeftButton, Qt::LeftButton);
  scrub_timer.start();
  for (const int travel : {8, 16, 26, 38, 30, 18}) {
    // One pointer move of the drag; the events it queued run, and nothing waits.
    send_mouse(*label, QEvent::MouseMove, origin + QPoint(drag_start + travel, 0), Qt::NoButton, Qt::LeftButton);
    field_values.push_back(weight->value());
    line_weights.push_back(line_params(doc, id).line_weight);
    depths.push_back(MainWindowTestAccess::active_session_undo_depth(window));
    frame(QStringLiteral("mid-drag"));
  }
  const auto scrub_ms = scrub_timer.elapsed();
  send_mouse(*label, QEvent::MouseButtonRelease, origin + QPoint(drag_start + 18, 0), Qt::LeftButton, Qt::NoButton);
  frame(QStringLiteral("released"));
  // Saved before any check, so a run on code without the fix still shows the drag.
  save_frame_strip("ui_822_line_weight_scrub_frames", frames);
  std::printf("[INFO] #822 scrub: 6 moves in %lld ms; field / line:", static_cast<long long>(scrub_ms));
  for (std::size_t step = 0; step < field_values.size(); ++step) {
    std::printf(" %.1f/%.1f", field_values[step], line_weights[step]);
  }
  std::printf("; undo depth %zu -> %zu\n", before, MainWindowTestAccess::active_session_undo_depth(window));

  // The field followed the pointer, up and back down, and the line followed the field at
  // every move: no pause was needed.
  CHECK(field_values.size() == 6);
  CHECK(field_values[0] > 4 && field_values[3] > field_values[0] && field_values[5] < field_values[3]);
  for (std::size_t step = 0; step < field_values.size(); ++step) {
    CHECK(line_weights[step] == field_values[step]);
    CHECK(depths[step] == before + 1);  // the step is recorded with the first value, once
  }
  CHECK(raster_matches_vector(doc, id));
  // The release ends the gesture: one editingFinished, one undo step for the whole drag.
  CHECK(finished == 1);
  const double scrubbed = weight->value();
  CHECK(line_params(doc, id).line_weight == scrubbed);
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == before + 1);
  process_events_for(400);  // nothing lands later
  CHECK(line_params(doc, id).line_weight == scrubbed);
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == before + 1);
  MainWindowTestAccess::undo(window);
  QApplication::processEvents();
  CHECK(line_params(doc, id).line_weight == 4 && weight->value() == 4);
  CHECK(raster_matches_vector(doc, id));
  MainWindowTestAccess::redo(window);
  QApplication::processEvents();
  CHECK(line_params(doc, id).line_weight == scrubbed && weight->value() == scrubbed);

  // A pause in the middle of a drag does not split it: the button is still down.
  const auto paused_before = MainWindowTestAccess::active_session_undo_depth(window);
  send_mouse(*label, QEvent::MouseButtonPress, origin, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*label, QEvent::MouseMove, origin + QPoint(drag_start + 10, 0), Qt::NoButton, Qt::LeftButton);
  const double paused_at = weight->value();
  CHECK(line_params(doc, id).line_weight == paused_at);
  process_events_for(450);
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == paused_before + 1);
  send_mouse(*label, QEvent::MouseMove, origin + QPoint(drag_start + 24, 0), Qt::NoButton, Qt::LeftButton);
  CHECK(weight->value() > paused_at && line_params(doc, id).line_weight == weight->value());
  send_mouse(*label, QEvent::MouseButtonRelease, origin + QPoint(drag_start + 24, 0), Qt::LeftButton, Qt::NoButton);
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == paused_before + 1);
  MainWindowTestAccess::undo(window);
  QApplication::processEvents();
  CHECK(line_params(doc, id).line_weight == scrubbed);

  // Arrow steps and typed digits (values set one after another, no events in between): the
  // first shows at once, the rest by the end of the event-loop pass, and they are one step
  // once no value has arrived for a quarter second.
  const auto stepped_before = MainWindowTestAccess::active_session_undo_depth(window);
  weight->setValue(20);
  CHECK(line_params(doc, id).line_weight == 20);
  weight->setValue(21);
  weight->setValue(22);
  CHECK(line_params(doc, id).line_weight == 20);  // one bake an event-loop pass: 21 is skipped
  QApplication::processEvents();
  CHECK(line_params(doc, id).line_weight == 22);
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == stepped_before + 1);
  process_events_for(400);
  CHECK(line_params(doc, id).line_weight == 22 && raster_matches_vector(doc, id));
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == stepped_before + 1);
  // After that pause the next value is a new step.
  weight->setValue(30);
  CHECK(line_params(doc, id).line_weight == 30);
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == stepped_before + 2);
  // Undo in the middle of a gesture takes the whole gesture back, and nothing lands after it.
  weight->setValue(31);
  MainWindowTestAccess::undo(window);
  CHECK(line_params(doc, id).line_weight == 22);
  process_events_for(400);
  CHECK(line_params(doc, id).line_weight == 22 && weight->value() == 22);
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == stepped_before + 1);

  // Another layer selected in the middle of a gesture: the value shown stays on the line it
  // was set on, as one step, and the newly selected line is not touched.
  const auto other = doc.allocate_layer_id();
  doc.add_layer(stroked_line_layer(other, doc, doc.width() * 0.25, doc.width() * 0.75, y + 60, 6, false, 0,
                                   VectorStrokeAlignment::Center));
  select_batch_layers(window, {id});
  const auto switched_before = MainWindowTestAccess::active_session_undo_depth(window);
  weight->setValue(40);
  weight->setValue(41);  // recorded for the end of the pass
  select_batch_layers(window, {other});
  CHECK(line_params(doc, id).line_weight == 41 && line_params(doc, other).line_weight == 6);
  CHECK(weight->value() == 6);
  process_events_for(400);
  CHECK(line_params(doc, id).line_weight == 41 && line_params(doc, other).line_weight == 6);
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == switched_before + 1);
}

// GitHub #822: the other bar fields that edit the selected shapes behave like Weight. Stroke
// width and Rectangle Radius show each value at once, on every selected shape, as one undo
// step a gesture; a scrub of a Polygon field, which always showed at once, is one step too.
void ui_options_bar_shape_fields_update_selected_shapes_live() {
  VectorSettingsGuard guard;
  SettingsValueRestorer saved_sides(QStringLiteral("tools/polygonSides"));
  SettingsValueRestorer saved_inset(QStringLiteral("tools/polygonStarInset"));
  SettingsValueRestorer saved_radius(QStringLiteral("tools/polygonCornerRadius"));
  MainWindow window; show_window(window);
  auto& doc = MainWindowTestAccess::document(window);
  const auto first = doc.allocate_layer_id(), second = doc.allocate_layer_id(), star = doc.allocate_layer_id();
  doc.add_layer(rectangle(first, 10, 130, {}, {210, 20, 30}));
  doc.add_layer(rectangle(second, 210, 130, {1, 3, 5, 7}, {10, 180, 40}));
  doc.add_layer(polygon_layer(star, 380, 5, 0));
  const auto stroke_width = [&](LayerId id) { return shape_content(doc, id).stroke.width; };
  const auto radius = [&](LayerId id) { return shape_content(doc, id).origination.front().corner_radii[0]; };
  const auto depth = [&] { return MainWindowTestAccess::active_session_undo_depth(window); };

  // Stroke width, two rectangles selected: a real scrub of its label.
  require_action_by_text(window, QStringLiteral("Rect"))->trigger();
  select_batch_layers(window, {first, second});
  QApplication::processEvents();
  auto* stroke_spin = field<QDoubleSpinBox>(window, "vectorStrokeWidthSpin");
  auto* stroke_label = field<QLabel>(window, "vectorStrokeWidthLabel");
  if (stroke_spin == nullptr || stroke_label == nullptr) return;
  const int drag_start = QApplication::startDragDistance();
  const auto before = depth();
  const auto scrub = [&](QLabel& label, const std::vector<int>& travels, const std::function<void()>& each) {
    const auto origin = label.rect().center();
    send_mouse(label, QEvent::MouseButtonPress, origin, Qt::LeftButton, Qt::LeftButton);
    for (const int travel : travels) {
      send_mouse(label, QEvent::MouseMove, origin + QPoint(drag_start + travel, 0), Qt::NoButton, Qt::LeftButton);
      each();
    }
    send_mouse(label, QEvent::MouseButtonRelease, origin + QPoint(drag_start + travels.back(), 0), Qt::LeftButton,
               Qt::NoButton);
  };
  int stroke_steps = 0;
  scrub(*stroke_label, {6, 12, 20, 14}, [&] {
    ++stroke_steps;
    CHECK(stroke_spin->value() != static_cast<double>(first));
    CHECK(stroke_width(first) == stroke_spin->value() && stroke_width(second) == stroke_spin->value());
    CHECK(depth() == before + 1);
  });
  CHECK(stroke_steps == 4);
  const double stroked = stroke_spin->value();
  CHECK(stroke_width(first) == stroked && stroke_width(second) == stroked);
  CHECK(raster_matches_vector(doc, first) && raster_matches_vector(doc, second));
  CHECK(depth() == before + 1);
  process_events_for(400);
  CHECK(depth() == before + 1);
  MainWindowTestAccess::undo(window);
  QApplication::processEvents();
  // One step back: each rectangle has its own width again (the fixture's is its id).
  CHECK(stroke_width(first) == static_cast<double>(first) && stroke_width(second) == static_cast<double>(second));
  CHECK(depth() == before);

  // A scrub down to 0 and back up only switches the stroke on the way: at 0 each shape
  // keeps the width it had, as a typed 0 always did.
  select_batch_layers(window, {first, second});  // Undo left only the active one selected
  stroke_spin->setValue(9);
  CHECK(stroke_width(first) == 9 && stroke_width(second) == 9);
  stroke_spin->setValue(0);
  QApplication::processEvents();
  CHECK(!shape_content(doc, first).stroke.enabled && !shape_content(doc, second).stroke.enabled);
  CHECK(stroke_width(first) == static_cast<double>(first) && stroke_width(second) == static_cast<double>(second));
  QMetaObject::invokeMethod(stroke_spin, "editingFinished", Qt::DirectConnection);
  CHECK(depth() == before + 1);
  MainWindowTestAccess::undo(window);
  QApplication::processEvents();
  CHECK(shape_content(doc, first).stroke.enabled && shape_content(doc, second).stroke.enabled && depth() == before);

  // Rectangle Radius: held arrow steps.
  select_batch_layers(window, {first, second});
  auto* radius_spin = field<QSpinBox>(window, "shapeCornerRadiusSpin");
  if (radius_spin == nullptr) return;
  for (const int value : {8, 9, 10, 11}) {
    radius_spin->setValue(value);
    QApplication::processEvents();
    CHECK(radius(first) == value && radius(second) == value);
    CHECK(depth() == before + 1);
  }
  QMetaObject::invokeMethod(radius_spin, "editingFinished", Qt::DirectConnection);
  CHECK(radius(first) == 11 && radius(second) == 11 && depth() == before + 1);
  CHECK(raster_matches_vector(doc, first) && raster_matches_vector(doc, second));
  MainWindowTestAccess::undo(window);
  QApplication::processEvents();
  CHECK(radius(first) == 0 && radius(second) == 1 && depth() == before);
  for (const auto corner : shape_content(doc, second).origination.front().corner_radii) CHECK(corner != 11);

  // Polygon Sides: a scrub of its label.
  require_action(window, "toolPolygonAction")->trigger();
  select_batch_layers(window, {star});
  QApplication::processEvents();
  auto* sides_spin = field<QSpinBox>(window, "polygonSidesSpin");
  auto* sides_label = options_bar_label(window, QStringLiteral("Sides"));
  if (sides_spin == nullptr || sides_label == nullptr) return;
  CHECK(sides_spin->value() == 5);
  const auto sides = [&] { return shape_content(doc, star).origination.front().polygon_sides; };
  const auto polygon_before = depth();
  int side_steps = 0;
  scrub(*sides_label, {2, 4, 7, 5}, [&] {
    ++side_steps;
    CHECK(sides_spin->value() > 5 && sides() == sides_spin->value());
    CHECK(depth() == polygon_before + 1);
  });
  CHECK(side_steps == 4);
  const int scrubbed_sides = sides_spin->value();
  CHECK(sides() == scrubbed_sides && raster_matches_vector(doc, star));
  std::printf("[INFO] #822 Sides scrub: 5 -> %d, undo depth %zu -> %zu\n", scrubbed_sides, polygon_before, depth());
  CHECK(depth() == polygon_before + 1);
  MainWindowTestAccess::undo(window);
  QApplication::processEvents();
  CHECK(sides() == 5 && depth() == polygon_before);
  // Separate clicks of the stepper stay separate steps.
  sides_spin->setValue(6);
  process_events_for(400);
  sides_spin->setValue(7);
  CHECK(sides() == 7 && depth() == polygon_before + 2);
}

// GitHub #822: showing every value must not make a scrub drag on a heavy selection. Three
// shapes covering most of a 4000 x 3000 canvas (a gradient fill, a pattern fill, a solid
// fill with a drop shadow), all selected, Stroke width stepped: the bakes run on a worker,
// so a value costs the field next to nothing, and values that arrive faster than they bake
// are skipped, not queued. Prints the timings.
void ui_options_bar_shape_scrub_heavy_selection_timing() {
  VectorSettingsGuard guard;
  MainWindow window; show_window(window);
  MainWindowTestAccess::create_document(window, 4000, 3000);
  QApplication::processEvents();
  auto* canvas = require_canvas(window);
  canvas->set_zoom(0.1);
  auto& doc = MainWindowTestAccess::document(window);
  PatternResource tile;
  tile.id = generate_pattern_uuid(); tile.name = "Scrub tile";
  tile.tile = solid_pixels(256, 256, PixelFormat::rgba8(), QColor(30, 140, 60));
  tile.provenance = PatternProvenance::Authored;
  doc.metadata().patterns.adopt(tile);
  const auto big = [&](LayerId id, double left, double top, const std::function<void(VectorShapeContent&)>& paint) {
    Layer layer(id, "Big " + std::to_string(id), PixelBuffer());
    LiveShapeParams params;
    params.kind = LiveShapeKind::Rectangle;
    params.left = left; params.top = top; params.right = left + 3400; params.bottom = top + 2400;
    params.index = 0;
    populate_live_shape_box_corners(params);
    VectorShapeContent content;
    content.path.subpaths = generate_live_shape_subpaths(params);
    content.origination.push_back(params);
    content.stroke.enabled = true; content.stroke.width = 4;
    content.stroke.content.kind = VectorFillKind::Solid; content.stroke.content.color = {20, 20, 20};
    paint(content);
    layer.set_vector_shape(std::move(content));
    layer.metadata()[kLayerMetadataVectorShape] = "1";
    update_vector_shape_raster(layer, Rect::from_size(doc.width(), doc.height()), &doc.metadata().patterns);
    return layer;
  };
  const auto gradient = doc.allocate_layer_id(), pattern = doc.allocate_layer_id(), styled = doc.allocate_layer_id();
  doc.add_layer(big(gradient, 100, 100, [](VectorShapeContent& content) {
    content.fill.kind = VectorFillKind::Gradient;
    content.fill.gradient.color_stops = {{0.0F, {230, 60, 40}}, {1.0F, {40, 80, 220}}};
    content.fill.gradient.alpha_stops = {{0.0F, 1.0F}, {1.0F, 1.0F}};
  }));
  doc.add_layer(big(pattern, 300, 300, [&](VectorShapeContent& content) {
    content.fill.kind = VectorFillKind::Pattern;
    content.fill.pattern_id = tile.id; content.fill.pattern_name = tile.name;
  }));
  {
    auto layer = big(styled, 500, 500, [](VectorShapeContent& content) {
      content.fill.kind = VectorFillKind::Solid; content.fill.color = {240, 200, 60};
    });
    LayerDropShadow shadow; shadow.enabled = true; shadow.size = 24; shadow.distance = 20;
    layer.layer_style().drop_shadows = {shadow};
    doc.add_layer(std::move(layer));
  }
  require_action_by_text(window, QStringLiteral("Rect"))->trigger();
  select_batch_layers(window, {gradient, pattern, styled});
  QApplication::processEvents();
  (void)process_events_until([&] { return canvas->render_settled(); }, 30000);
  auto* stroke_spin = field<QDoubleSpinBox>(window, "vectorStrokeWidthSpin");
  if (stroke_spin == nullptr) return;
  const auto width_of = [&](LayerId id) { return shape_content(doc, id).stroke.width; };
  const auto before = MainWindowTestAccess::active_session_undo_depth(window);

  // The first value records the undo step at once; the pixels come from a worker, so the
  // layers still hold the old width when the field's handler returns.
  QElapsedTimer timer;
  timer.start();
  stroke_spin->setValue(7);
  qint64 slowest_value_ms = timer.elapsed();
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == before + 1);
  CHECK(width_of(gradient) == 4 && width_of(pattern) == 4 && width_of(styled) == 4);
  // Values one event-loop pass apart, as a scrub delivers them: none waits for a bake, a
  // finished bake lands while newer values wait, and the newest lands last.
  constexpr int kSteps = 12;
  std::vector<double> landed;
  QElapsedTimer scrub;
  scrub.start();
  for (int step = 1; step <= kSteps; ++step) {
    timer.restart();
    stroke_spin->setValue(7 + step * 3);
    slowest_value_ms = std::max(slowest_value_ms, timer.elapsed());
    process_events_for(120);
    if (landed.empty() || landed.back() != width_of(gradient)) landed.push_back(width_of(gradient));
    CHECK(width_of(pattern) == width_of(gradient) && width_of(styled) == width_of(gradient));
  }
  const double last = 7 + kSteps * 3;
  CHECK(process_events_until([&] { return width_of(gradient) == last; }, 30000));
  const auto settled_ms = scrub.elapsed();
  CHECK(width_of(pattern) == last && width_of(styled) == last);
  CHECK(std::is_sorted(landed.begin(), landed.end()));
  CHECK(raster_matches_vector(doc, gradient) && raster_matches_vector(doc, pattern) &&
        raster_matches_vector(doc, styled));
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == before + 1);

  QMetaObject::invokeMethod(stroke_spin, "editingFinished", Qt::DirectConnection);
  CHECK(width_of(gradient) == last);
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == before + 1);

  // A value typed and the field left before its bake is done: the end of the gesture bakes
  // it, once, and nothing lands afterwards.
  stroke_spin->setValue(60);
  CHECK(width_of(gradient) == last);
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == before + 2);
  timer.restart();
  QMetaObject::invokeMethod(stroke_spin, "editingFinished", Qt::DirectConnection);
  const auto finish_ms = timer.elapsed();
  CHECK(width_of(gradient) == 60 && width_of(pattern) == 60 && width_of(styled) == 60);
  CHECK(raster_matches_vector(doc, gradient) && raster_matches_vector(doc, pattern) &&
        raster_matches_vector(doc, styled));
  process_events_for(300);
  CHECK(width_of(gradient) == 60 && raster_matches_vector(doc, gradient));
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == before + 2);
  std::printf("[TIMING] #822 heavy scrub, 3 shapes of 3400x2400 on 4000x3000 (gradient, pattern, drop shadow): "
              "slowest value %lld ms on the UI thread, %zu of %d values shown on the way, all shown %lld ms after "
              "the first, one bake at the end of a gesture %lld ms\n",
              static_cast<long long>(slowest_value_ms), landed.size(), kSteps + 1,
              static_cast<long long>(settled_ms), static_cast<long long>(finish_ms));
  // A value costs the field a small part of what baking it costs.
  CHECK(slowest_value_ms <= std::max<qint64>(finish_ms / 2, 60));
  MainWindowTestAccess::undo(window);
  QApplication::processEvents();
  CHECK(width_of(gradient) == last && width_of(pattern) == last && width_of(styled) == last);
  CHECK(raster_matches_vector(doc, gradient));
  // Undo while a bake is running takes the whole gesture back, and the bake never lands.
  stroke_spin->setValue(20);
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == before + 2);
  MainWindowTestAccess::undo(window);
  CHECK(width_of(gradient) == last);
  process_events_for(1500);
  CHECK(width_of(gradient) == last && width_of(pattern) == last && width_of(styled) == last);
  CHECK(raster_matches_vector(doc, gradient));
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == before + 1);
  MainWindowTestAccess::undo(window);
  QApplication::processEvents();
  CHECK(width_of(gradient) == 4 && width_of(pattern) == 4 && width_of(styled) == 4);
  CHECK(raster_matches_vector(doc, gradient));
}

// GitHub #822 follow-up: the size fields (the bar's W and H, the Style row's pair behind
// them, the Properties panel's X / Y / W / H) changed at once, but the shape was resized only
// when the drag paused for a quarter second. Every value now shows on the shape as it
// arrives, always scaled from the shape as the gesture found it, and a gesture is one
// "Shape size" undo step.
void ui_shape_size_fields_resize_the_shape_live() {
  VectorSettingsGuard guard;
  MainWindow window; show_window(window);
  auto* canvas = require_canvas(window);
  auto& doc = MainWindowTestAccess::document(window);
  const auto id = doc.allocate_layer_id(), other = doc.allocate_layer_id();
  doc.add_layer(rectangle(id, 60, 200, {8, 8, 8, 8}, {40, 90, 200}));  // 200 x 80 at 60, 20
  doc.add_layer(rectangle(other, 330, 100, {}, {200, 60, 40}));
  // Its bar shows W [link] H for any shape (a shape tool's sizes only its own kind, GitHub #858).
  require_action_by_text(window, QStringLiteral("Path Select"))->trigger();
  select_batch_layers(window, {id});
  canvas->zoom_to_document_rect(QRect(20, 0, 420, 130));
  QApplication::processEvents();
  auto* width = field<QDoubleSpinBox>(window, "vectorShapeWidthSpin");
  auto* height = field<QDoubleSpinBox>(window, "vectorShapeHeightSpin");
  auto* link = field<QPushButton>(window, "vectorShapeLinkSizeButton");
  auto* label = options_bar_label(window, QStringLiteral("W"));
  if (width == nullptr || height == nullptr || link == nullptr || label == nullptr) return;
  CHECK(width->isVisible() && width->value() == 200 && height->value() == 80);
  const auto box = [&](LayerId layer) { return *shape_content(doc, layer).path.bounds(); };
  const auto box_width = [&](LayerId layer) { return box(layer).right - box(layer).left; };
  const auto box_height = [&](LayerId layer) { return box(layer).bottom - box(layer).top; };
  const auto depth = [&] { return MainWindowTestAccess::active_session_undo_depth(window); };
  const Layer original = *std::as_const(doc).find_layer(id);
  int finished = 0;
  QObject::connect(width, &QAbstractSpinBox::editingFinished, width, [&finished] { ++finished; });

  std::vector<std::pair<QImage, QString>> frames;
  const auto frame = [&](const QString& what) {
    canvas->document_changed();
    frames.emplace_back(canvas->grab().toImage(), QStringLiteral("%1\nW field %2, shape %3 px wide")
                                                      .arg(what)
                                                      .arg(width->value())
                                                      .arg(box_width(id)));
  };
  const auto before = depth();
  const int drag_start = QApplication::startDragDistance();
  const auto origin = label->rect().center();
  std::vector<double> field_values, shape_widths;
  std::vector<std::size_t> depths;
  frame(QStringLiteral("before the scrub"));
  send_mouse(*label, QEvent::MouseButtonPress, origin, Qt::LeftButton, Qt::LeftButton);
  for (const int travel : {20, 50, 90, 130, 80, 40}) {
    send_mouse(*label, QEvent::MouseMove, origin + QPoint(drag_start + travel, 0), Qt::NoButton, Qt::LeftButton);
    field_values.push_back(width->value());
    shape_widths.push_back(box_width(id));
    depths.push_back(depth());
    frame(QStringLiteral("mid-drag"));
  }
  // Back where the drag began, still held: the shape is the one the gesture found, to the
  // last digit. Each value scales that shape, never the previous value's.
  send_mouse(*label, QEvent::MouseMove, origin, Qt::NoButton, Qt::LeftButton);
  const double back_field = width->value();
  const bool back_exact = shape_content(doc, id).path == original.vector_shape()->path &&
                          shape_content(doc, id).origination == original.vector_shape()->origination;
  const bool back_pixels = same_layer_content(*std::as_const(doc).find_layer(id), original);
  send_mouse(*label, QEvent::MouseMove, origin + QPoint(drag_start + 60, 0), Qt::NoButton, Qt::LeftButton);
  send_mouse(*label, QEvent::MouseButtonRelease, origin + QPoint(drag_start + 60, 0), Qt::LeftButton, Qt::NoButton);
  frame(QStringLiteral("released"));
  // Saved before any check, so a run on code without the fix still shows the drag.
  save_frame_strip("ui_822_size_scrub_frames", frames);
  std::printf("[INFO] #822 size scrub: W field / shape width:");
  for (std::size_t step = 0; step < field_values.size(); ++step) {
    std::printf(" %.1f/%.1f", field_values[step], shape_widths[step]);
  }
  std::printf("; undo depth %zu -> %zu\n", before, depth());

  CHECK(field_values.size() == 6 && field_values[3] > field_values[0] && field_values[5] < field_values[3]);
  for (std::size_t step = 0; step < field_values.size(); ++step) {
    CHECK(std::abs(shape_widths[step] - field_values[step]) < 1e-6);
    CHECK(depths[step] == before + 1);  // the step is recorded with the first value, once
  }
  CHECK(back_field == 200 && back_exact && back_pixels);
  CHECK(finished == 1);
  const double scrubbed = width->value();
  CHECK(scrubbed > 200 && scrubbed < field_values[3]);
  CHECK(std::abs(box_width(id) - scrubbed) < 1e-6 && std::abs(box_height(id) - 80) < 1e-6);
  CHECK(std::abs(box(id).left - 60) < 1e-6 && std::abs(box(id).top - 20) < 1e-6);  // about its top-left
  CHECK(raster_matches_vector(doc, id));
  // Still a live rounded rectangle, and its corners are the 8 px ones scaled once, from the
  // start to this width, not once for every size the drag passed.
  {
    auto once = original.vector_shape()->origination.front();
    scale_live_shape_params(once, scrubbed / 200.0, 1.0, 60.0 - 60.0 * scrubbed / 200.0, 0.0);
    CHECK(shape_content(doc, id).origination.size() == 1);
    const auto& now = shape_content(doc, id).origination.front();
    CHECK(now.kind == LiveShapeKind::RoundedRectangle && now.corner_radii[0] > 8.0);
    CHECK(std::abs(now.corner_radii[0] - once.corner_radii[0]) < 1e-9);
  }
  CHECK(depth() == before + 1);
  process_events_for(400);  // nothing lands later
  CHECK(std::abs(box_width(id) - scrubbed) < 1e-6 && depth() == before + 1);
  MainWindowTestAccess::undo(window);
  QApplication::processEvents();
  CHECK(shape_content(doc, id).path == original.vector_shape()->path && width->value() == 200);
  MainWindowTestAccess::redo(window);
  QApplication::processEvents();
  CHECK(std::abs(box_width(id) - scrubbed) < 1e-6 && width->value() == scrubbed);
  MainWindowTestAccess::undo(window);
  QApplication::processEvents();

  // A rest in the middle of a drag does not split it.
  send_mouse(*label, QEvent::MouseButtonPress, origin, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*label, QEvent::MouseMove, origin + QPoint(drag_start + 10, 0), Qt::NoButton, Qt::LeftButton);
  CHECK(std::abs(box_width(id) - width->value()) < 1e-6);
  process_events_for(450);
  CHECK(depth() == before + 1);
  const double rested_at = width->value();
  send_mouse(*label, QEvent::MouseMove, origin + QPoint(drag_start + 30, 0), Qt::NoButton, Qt::LeftButton);
  send_mouse(*label, QEvent::MouseButtonRelease, origin + QPoint(drag_start + 30, 0), Qt::LeftButton, Qt::NoButton);
  CHECK(width->value() > rested_at && std::abs(box_width(id) - width->value()) < 1e-6 && depth() == before + 1);
  MainWindowTestAccess::undo(window);
  QApplication::processEvents();
  CHECK(depth() == before && box_width(id) == 200);

  // Linked: typed digits (values one after another) keep the proportion of the shape the
  // gesture began with, 200 : 80, and are one step. The first shows at once, a later one
  // when the event-loop pass ends.
  link->click();
  CHECK(link->isChecked());
  width->setValue(300);
  CHECK(std::abs(box_width(id) - 300) < 1e-6 && std::abs(box_height(id) - 120) < 1e-6);
  width->setValue(275);
  width->setValue(250);
  CHECK(std::abs(box_width(id) - 300) < 1e-6);  // one bake an event-loop pass: 275 is skipped
  QApplication::processEvents();
  CHECK(std::abs(box_width(id) - 250) < 1e-6 && std::abs(box_height(id) - 100) < 1e-6);
  CHECK(height->value() == 100 && depth() == before + 1);
  QMetaObject::invokeMethod(width, "editingFinished", Qt::DirectConnection);
  CHECK(depth() == before + 1 && raster_matches_vector(doc, id));
  link->click();
  CHECK(!link->isChecked());

  // The Properties panel's X: the shape moves with each value, one step.
  MainWindowTestAccess::show_panel(window, QStringLiteral("propertiesDock"));
  QApplication::processEvents();
  auto* x = field<QDoubleSpinBox>(window, "propertiesShapeXSpin");
  auto* properties_width = field<QDoubleSpinBox>(window, "propertiesShapeWidthSpin");
  if (x == nullptr || properties_width == nullptr) return;
  CHECK(x->value() == 60 && properties_width->value() == 250);
  x->setValue(100);
  CHECK(std::abs(box(id).left - 100) < 1e-6 && std::abs(box_width(id) - 250) < 1e-6);
  CHECK(depth() == before + 2);
  x->setValue(140);
  QApplication::processEvents();
  CHECK(std::abs(box(id).left - 140) < 1e-6 && std::abs(box(id).right - 390) < 1e-6);
  process_events_for(400);  // a quarter second without a value ends the gesture
  CHECK(std::abs(box(id).left - 140) < 1e-6 && depth() == before + 2);
  // Its W, after that pause, is the next step.
  properties_width->setValue(200);
  CHECK(std::abs(box_width(id) - 200) < 1e-6 && std::abs(box(id).left - 140) < 1e-6);
  CHECK(width->value() == 200 && depth() == before + 3);

  // Undo in the middle of a gesture takes the whole gesture back, and nothing lands after it.
  properties_width->setValue(180);  // recorded for the end of the pass
  MainWindowTestAccess::undo(window);
  CHECK(std::abs(box_width(id) - 250) < 1e-6);
  process_events_for(400);
  CHECK(std::abs(box_width(id) - 250) < 1e-6 && width->value() == 250 && depth() == before + 2);

  // Another layer selected in the middle of a gesture: the size stays on the shape it was
  // set on, as one step, and the newly selected shape is not touched.
  width->setValue(280);
  width->setValue(290);  // recorded for the end of the pass
  select_batch_layers(window, {other});
  CHECK(std::abs(box_width(id) - 290) < 1e-6 && std::abs(box_width(other) - 100) < 1e-6);
  CHECK(width->value() == 100);
  process_events_for(400);
  CHECK(std::abs(box_width(id) - 290) < 1e-6 && std::abs(box_width(other) - 100) < 1e-6);
  CHECK(depth() == before + 3);
}

// GitHub #822 follow-up: a size scrub on a large shape must not hold the field. A gradient
// shape with a drop shadow covering most of a 4000 x 3000 canvas: each size is baked on a
// worker, sizes that arrive faster than they bake are skipped, and the end of the gesture
// leaves the last one. Prints the timings.
void ui_shape_size_scrub_heavy_shape_timing() {
  VectorSettingsGuard guard;
  MainWindow window; show_window(window);
  MainWindowTestAccess::create_document(window, 4000, 3000);
  QApplication::processEvents();
  auto* canvas = require_canvas(window);
  canvas->set_zoom(0.1);
  auto& doc = MainWindowTestAccess::document(window);
  const auto id = doc.allocate_layer_id();
  {
    Layer layer(id, "Big", PixelBuffer());
    LiveShapeParams params;
    params.kind = LiveShapeKind::Rectangle;
    params.left = 100; params.top = 100; params.right = 3500; params.bottom = 2500;
    params.index = 0;
    populate_live_shape_box_corners(params);
    VectorShapeContent content;
    content.path.subpaths = generate_live_shape_subpaths(params);
    content.origination.push_back(params);
    content.fill.kind = VectorFillKind::Gradient;
    content.fill.gradient.color_stops = {{0.0F, {230, 60, 40}}, {1.0F, {40, 80, 220}}};
    content.fill.gradient.alpha_stops = {{0.0F, 1.0F}, {1.0F, 1.0F}};
    content.stroke.enabled = true; content.stroke.width = 12;
    content.stroke.content.kind = VectorFillKind::Solid; content.stroke.content.color = {20, 20, 20};
    layer.set_vector_shape(std::move(content));
    layer.metadata()[kLayerMetadataVectorShape] = "1";
    update_vector_shape_raster(layer, Rect::from_size(doc.width(), doc.height()), nullptr);
    LayerDropShadow shadow; shadow.enabled = true; shadow.size = 24; shadow.distance = 20;
    layer.layer_style().drop_shadows = {shadow};
    doc.add_layer(std::move(layer));
  }
  require_action_by_text(window, QStringLiteral("Path Select"))->trigger();
  select_batch_layers(window, {id});
  QApplication::processEvents();
  (void)process_events_until([&] { return canvas->render_settled(); }, 30000);
  auto* width = field<QDoubleSpinBox>(window, "vectorShapeWidthSpin");
  if (width == nullptr) return;
  CHECK(width->value() == 3400);
  const auto box_width = [&] {
    const auto bounds = *shape_content(doc, id).path.bounds();
    return bounds.right - bounds.left;
  };
  const auto depth = [&] { return MainWindowTestAccess::active_session_undo_depth(window); };
  const auto before = depth();

  // The first value records the undo step at once; the pixels come from a worker.
  QElapsedTimer timer;
  timer.start();
  width->setValue(3380);
  qint64 slowest_value_ms = timer.elapsed();
  CHECK(depth() == before + 1);
  CHECK(box_width() == 3400);
  constexpr int kSteps = 12;
  std::vector<double> landed;
  QElapsedTimer scrub;
  scrub.start();
  for (int step = 1; step <= kSteps; ++step) {
    timer.restart();
    width->setValue(3380 - step * 40);
    slowest_value_ms = std::max(slowest_value_ms, timer.elapsed());
    process_events_for(120);
    if (landed.empty() || landed.back() != box_width()) landed.push_back(box_width());
  }
  const double last = 3380 - kSteps * 40;
  CHECK(process_events_until([&] { return std::abs(box_width() - last) < 1e-6; }, 30000));
  const auto settled_ms = scrub.elapsed();
  CHECK(std::is_sorted(landed.rbegin(), landed.rend()));
  CHECK(raster_matches_vector(doc, id));
  CHECK(depth() == before + 1);
  QMetaObject::invokeMethod(width, "editingFinished", Qt::DirectConnection);
  CHECK(std::abs(box_width() - last) < 1e-6 && depth() == before + 1);

  // A value typed and the field left before its bake is done: the end of the gesture bakes
  // it, once, and nothing lands afterwards.
  width->setValue(2000);
  CHECK(std::abs(box_width() - last) < 1e-6 && depth() == before + 2);
  timer.restart();
  QMetaObject::invokeMethod(width, "editingFinished", Qt::DirectConnection);
  const auto finish_ms = timer.elapsed();
  CHECK(std::abs(box_width() - 2000) < 1e-6 && raster_matches_vector(doc, id));
  process_events_for(300);
  CHECK(std::abs(box_width() - 2000) < 1e-6 && raster_matches_vector(doc, id) && depth() == before + 2);
  std::printf("[TIMING] #822 heavy size scrub, a 3400x2400 gradient shape with a drop shadow on 4000x3000: "
              "slowest value %lld ms on the UI thread, %zu of %d sizes shown on the way, all shown %lld ms after "
              "the first, one bake at the end of a gesture %lld ms\n",
              static_cast<long long>(slowest_value_ms), landed.size(), kSteps + 1,
              static_cast<long long>(settled_ms), static_cast<long long>(finish_ms));
  CHECK(slowest_value_ms <= std::max<qint64>(finish_ms / 2, 60));
  // Undo while a bake is running takes the whole gesture back, and the bake never lands.
  width->setValue(2600);
  CHECK(depth() == before + 3);
  MainWindowTestAccess::undo(window);
  CHECK(std::abs(box_width() - 2000) < 1e-6);
  process_events_for(1200);
  CHECK(std::abs(box_width() - 2000) < 1e-6 && raster_matches_vector(doc, id) && depth() == before + 2);
  MainWindowTestAccess::undo(window);
  MainWindowTestAccess::undo(window);
  QApplication::processEvents();
  CHECK(box_width() == 3400 && raster_matches_vector(doc, id) && depth() == before);
}

} // namespace

std::vector<patchy::test::TestCase> batch_appearance_tests() {
  return {
    {"ui_batch_shape_fields_radii_and_full_apply", ui_batch_shape_fields_radii_and_full_apply},
    {"ui_batch_shape_same_value_and_nested_picker_cancel", ui_batch_shape_same_value_and_nested_picker_cancel},
    {"ui_batch_style_occurrences_missing_and_navigation", ui_batch_style_occurrences_missing_and_navigation},
    {"ui_batch_style_gradient_placement_and_picker_checkpoint", ui_batch_style_gradient_placement_and_picker_checkpoint},
    {"ui_batch_style_stack_order_full_apply_and_no_style", ui_batch_style_stack_order_full_apply_and_no_style},
    {"ui_batch_shape_mixed_geometry_compound_and_reset", ui_batch_shape_mixed_geometry_compound_and_reset},
    {"ui_batch_style_transaction_groups_and_row_selection", ui_batch_style_transaction_groups_and_row_selection},
    {"ui_batch_shape_transaction_cancel_and_noop", ui_batch_shape_transaction_cancel_and_noop},
    {"ui_batch_style_pattern_collision_cancel_undo", ui_batch_style_pattern_collision_cancel_undo},
    {"ui_batch_shape_editor_entries_and_document_switch", ui_batch_shape_editor_entries_and_document_switch},
    {"ui_batch_shape_toolbar_pattern_collision", ui_batch_shape_toolbar_pattern_collision},
    {"ui_batch_shape_toolbar_undo_selection_and_psd", ui_batch_shape_toolbar_undo_selection_and_psd},
    {"ui_line_options_bar_edits_selected_line", ui_line_options_bar_edits_selected_line},
    {"ui_shape_appearance_line_arrowheads", ui_shape_appearance_line_arrowheads},
    {"ui_shape_appearance_arrowhead_size", ui_shape_appearance_arrowhead_size},
    {"ui_shape_appearance_arrowheads_multiple_lines", ui_shape_appearance_arrowheads_multiple_lines},
    {"ui_shape_appearance_polygon_geometry_and_sides", ui_shape_appearance_polygon_geometry_and_sides},
    {"ui_shape_appearance_polygon_corner_radius", ui_shape_appearance_polygon_corner_radius},
    {"ui_star_inner_radius_and_curves_edit_in_properties_and_shape_appearance",
     ui_star_inner_radius_and_curves_edit_in_properties_and_shape_appearance},
    {"ui_polygon_corner_radius_edits_keep_a_straight_part_of_each_side",
     ui_polygon_corner_radius_edits_keep_a_straight_part_of_each_side},
    {"ui_shape_appearance_polygons_multiple", ui_shape_appearance_polygons_multiple},
    {"ui_shape_appearance_custom_path_geometry", ui_shape_appearance_custom_path_geometry},
    {"ui_shape_appearance_custom_shape_picker", ui_shape_appearance_custom_shape_picker},
    {"ui_shape_appearance_polygon_drawn_with_tool", ui_shape_appearance_polygon_drawn_with_tool},
    {"ui_shape_appearance_polygon_moved_after_drawing", ui_shape_appearance_polygon_moved_after_drawing},
    {"ui_shape_appearance_picker_shows_stamped_shape", ui_shape_appearance_picker_shows_stamped_shape},
    {"ui_shape_appearance_radius_section_layout", ui_shape_appearance_radius_section_layout},
    {"ui_shape_appearance_line_weight_in_geometry", ui_shape_appearance_line_weight_in_geometry},
    {"ui_line_tool_new_line_stroke_is_centered", ui_line_tool_new_line_stroke_is_centered},
    {"ui_line_tool_new_arrowheads_default_size", ui_line_tool_new_arrowheads_default_size},
    {"ui_shape_appearance_inside_stroke_hint_on_lines", ui_shape_appearance_inside_stroke_hint_on_lines},
    {"ui_shape_appearance_density_note_names_what_spreads", ui_shape_appearance_density_note_names_what_spreads},
    {"ui_shape_appearance_arrowheads_grow_large", ui_shape_appearance_arrowheads_grow_large},
    {"ui_shape_appearance_gimp_shapes_show_live_sections", ui_shape_appearance_gimp_shapes_show_live_sections},
    {"ui_shape_appearance_preview_shows_only_finished_renders", ui_shape_appearance_preview_shows_only_finished_renders},
    {"ui_options_bar_line_weight_scrub_updates_the_line_live", ui_options_bar_line_weight_scrub_updates_the_line_live},
    {"ui_options_bar_shape_fields_update_selected_shapes_live", ui_options_bar_shape_fields_update_selected_shapes_live},
    {"ui_options_bar_shape_scrub_heavy_selection_timing", ui_options_bar_shape_scrub_heavy_selection_timing},
    {"ui_shape_size_fields_resize_the_shape_live", ui_shape_size_fields_resize_the_shape_live},
    {"ui_shape_size_scrub_heavy_shape_timing", ui_shape_size_scrub_heavy_shape_timing},
  };
}
