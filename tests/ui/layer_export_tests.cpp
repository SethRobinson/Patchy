// The layer row context menu's size and submenus (#461) and the layer export actions in its
// Export submenu (#462): Quick Export as PNG and Export As....
#include "core/layer_metadata.hpp"
#include "core/vector_live_shapes.hpp"
#include "core/vector_raster.hpp"
#include "core/vector_shape.hpp"
#include "psd/psd_text_runs.hpp"
#include "ui/app_settings.hpp"
#include "ui/layer_thumbnail_size.hpp"
#include "ui/main_window.hpp"
#include "ui/qt_paths.hpp"
#include "test_harness.hpp"
#include "unicode_path_names.hpp"
#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QPixmap>
#include <QListWidget>
#include <QMenu>
#include <QPainter>
#include <QPushButton>
#include <QStatusBar>
#include <QStringList>
#include <QTest>
#include <QTimer>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>
#include "scripting_test_support.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

namespace {

using namespace patchy::test::ui;

// The tallest the row menu may be at the current style. A 1366x768 screen with a taskbar
// leaves about 720 px; the margin keeps room for entries a later change adds.
constexpr int kLayerMenuMaxHeight = 680;

patchy::PixelBuffer clear_pixels(int width, int height) {
  return solid_pixels(width, height, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0));
}

patchy::Layer solid_layer(patchy::Document& doc, const std::string& name, QRect rect, QColor color) {
  patchy::Layer layer(doc.allocate_layer_id(), name,
                      solid_pixels(rect.width(), rect.height(), patchy::PixelFormat::rgba8(), color));
  layer.set_bounds(patchy::Rect{rect.x(), rect.y(), rect.width(), rect.height()});
  return layer;
}

QStringList action_names(const QMenu& menu) {
  QStringList names;
  for (auto* action : menu.actions()) {
    names.push_back(action->isSeparator() ? QStringLiteral("-") : action->objectName());
  }
  return names;
}

struct RowMenuSeen {
  bool shown{false};
  int rows{0};  // visible top-level entries, separators not counted
  int height{0};
  QStringList texts;
  QStringList submenus;
  QStringList merge;
  QStringList merge_submenus;  // the Merge submenu's own submenus (Combine Shapes, #839)
  QStringList shape_attributes;
  QStringList rasterize;
  QStringList export_entries;
  QStringList export_texts;
};

// Right-clicks the named row's name label and reads the row menu; `artifact` saves the
// menu with its `open_menu` submenu (Export unless named) open over the window.
RowMenuSeen read_row_menu(patchy::ui::MainWindow& window, QListWidget& layers, const QString& row_name,
                          const std::string& artifact = std::string(),
                          const QString& open_menu = QStringLiteral("layerContextExportMenu")) {
  RowMenuSeen seen;
  QTimer::singleShot(0, guarded([&, open_menu] {
    QMenu* row_menu = nullptr;
    for (auto* widget : QApplication::topLevelWidgets()) {
      auto* menu = qobject_cast<QMenu*>(widget);
      if (menu != nullptr && menu->isVisible() && menu->objectName() == QStringLiteral("layerContextMenu")) {
        row_menu = menu;
        break;
      }
    }
    CHECK(row_menu != nullptr);
    if (row_menu == nullptr) {
      return;
    }
    seen.shown = true;
    seen.height = row_menu->sizeHint().height();
    QAction* export_entry = nullptr;
    for (auto* action : row_menu->actions()) {
      if (action->isSeparator() || !action->isVisible()) {
        continue;
      }
      ++seen.rows;
      seen.texts.push_back(action->text().remove(QLatin1Char('&')));
      if (auto* submenu = action->menu(); submenu != nullptr) {
        seen.submenus.push_back(submenu->objectName());
        if (submenu->objectName() == open_menu) {
          export_entry = action;
        }
        if (submenu->objectName() == QStringLiteral("layerContextMergeMenu")) {
          seen.merge = action_names(*submenu);
          for (auto* entry : submenu->actions()) {
            if (entry->menu() != nullptr) {
              seen.merge_submenus.push_back(entry->menu()->objectName());
            }
          }
        } else if (submenu->objectName() == QStringLiteral("layerContextShapeAttributesMenu")) {
          seen.shape_attributes = action_names(*submenu);
        } else if (submenu->objectName() == QStringLiteral("layerContextRasterizeMenu")) {
          seen.rasterize = action_names(*submenu);
        } else if (submenu->objectName() == QStringLiteral("layerContextExportMenu")) {
          seen.export_entries = action_names(*submenu);
          for (auto* entry : submenu->actions()) {
            seen.export_texts.push_back(entry->text().remove(QLatin1Char('&')));
          }
        }
      }
    }
    if (!artifact.empty()) {
      save_widget_artifact(artifact + "_menu", *row_menu);
    }
    if (!artifact.empty() && export_entry != nullptr) {
      row_menu->setActiveAction(export_entry);
      QTest::keyClick(row_menu, Qt::Key_Right);
      QApplication::processEvents();
      auto* submenu = export_entry->menu();
      if (submenu->isVisible()) {
        const auto origin = window.mapToGlobal(QPoint(0, 0));
        QRect crop;
        for (QWidget* popup : {static_cast<QWidget*>(row_menu), static_cast<QWidget*>(submenu)}) {
          crop = crop.united(QRect(popup->mapToGlobal(QPoint(0, 0)) - origin, popup->size()));
        }
        crop = crop.adjusted(-12, -12, 12, 12);
        QImage shot(crop.size(), QImage::Format_ARGB32_Premultiplied);
        shot.fill(window.palette().color(QPalette::Window));
        {
          QPainter painter(&shot);
          painter.drawPixmap(-crop.topLeft(), window.grab());
          for (QWidget* popup : {static_cast<QWidget*>(row_menu), static_cast<QWidget*>(submenu)}) {
            painter.drawPixmap(popup->mapToGlobal(QPoint(0, 0)) - origin - crop.topLeft(), popup->grab());
          }
        }
        save_image_artifact(artifact + (open_menu == QStringLiteral("layerContextExportMenu") ? "_export_submenu"
                                                                                             : "_submenu"),
                            shot);
        submenu->close();
      }
    }
    row_menu->close();
  }));
  auto* row = layers.itemWidget(require_layer_item(layers, row_name));
  auto* name = row != nullptr ? row->findChild<QWidget*>(QStringLiteral("layerRowName")) : nullptr;
  CHECK(name != nullptr);
  if (name != nullptr) {
    const auto local = name->rect().center();
    QContextMenuEvent event(QContextMenuEvent::Mouse, local, name->mapToGlobal(local));
    QApplication::sendEvent(name, &event);
  }
  QApplication::processEvents();
  return seen;
}

void ui_layer_context_menu_fits_short_screens() {
  patchy::ui::MainWindow window;
  window.resize(1366, 728);
  patchy::Document built(200, 120, patchy::PixelFormat::rgba8());
  built.add_layer(solid_layer(built, "Paper", QRect(0, 0, 200, 120), QColor(Qt::white)));
  built.add_layer(solid_layer(built, "Sun", QRect(40, 20, 50, 50), QColor(240, 180, 40)));
  patchy::Layer text_layer(built.allocate_layer_id(), "Title", clear_pixels(1, 1));
  text_layer.set_bounds(patchy::Rect{20, 80, 1, 1});
  text_layer.metadata()[patchy::kLayerMetadataText] = "Title";
  text_layer.metadata()[patchy::kLayerMetadataTextSize] = "24";
  text_layer.metadata()[patchy::kLayerMetadataTextColor] = "#101010";
  text_layer.metadata()[patchy::kLayerMetadataTextFont] = QApplication::font().family().toStdString();
  built.add_layer(std::move(text_layer));
  patchy::Layer group(built.allocate_layer_id(), "Folder", patchy::LayerKind::Group);
  group.add_child(solid_layer(built, "Dot", QRect(5, 5, 8, 8), QColor(30, 90, 200)));
  built.add_layer(std::move(group));
  window.add_document_session(std::move(built), QStringLiteral("Menu Size"));
  show_window(window);
  auto* layers = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layers != nullptr);
  if (layers == nullptr) {
    return;
  }

  const auto pixel = read_row_menu(window, *layers, QStringLiteral("Sun"), "issue461_layer_menu");
  CHECK(pixel.shown);
  CHECK(pixel.rows <= 18);
  CHECK(pixel.height > 0 && pixel.height < kLayerMenuMaxHeight);
  std::printf("[INFO] pixel layer menu: %d rows, %d px\n", pixel.rows, pixel.height);
  CHECK(pixel.texts.value(0) == QStringLiteral("Edit Layer Styles..."));
  CHECK(!pixel.texts.contains(QStringLiteral("Visible")));
  for (const auto* hidden : {"Merge Visible", "Flatten Image", "Rasterize (including layer style)",
                             "Trace Image to Shapes...", "Duplicate Layer to Document..."}) {
    CHECK(!pixel.texts.contains(QLatin1String(hidden)));
  }
  CHECK(pixel.texts.contains(QStringLiteral("Merge Down")));
  // Merge, Rasterize and Smart Objects follow Merge Down; Export ends the menu (Thumbnail Size
  // moved to the thumbnail's own menu, #481).
  const auto merge = pixel.submenus.indexOf(QStringLiteral("layerContextMergeMenu"));
  CHECK(merge >= 0 && pixel.submenus.value(merge + 1) == QStringLiteral("layerContextRasterizeMenu") &&
        pixel.submenus.value(merge + 2) == QStringLiteral("layerContextSmartObjectsMenu"));
  const auto exports = pixel.submenus.indexOf(QStringLiteral("layerContextExportMenu"));
  CHECK(exports >= 0 && pixel.submenus.value(exports - 1) == QStringLiteral("layerContextVectorMaskMenu") &&
        exports == pixel.submenus.size() - 1);
  CHECK(!pixel.submenus.contains(QStringLiteral("layerThumbnailSizeMenu")));
  CHECK(pixel.merge == (QStringList{QStringLiteral("layerContextMergeVisibleLayersAction"), QString(),
                                    QStringLiteral("layerMergeSelectedToNewAction"),
                                    QStringLiteral("imageFlattenAction")}));
  CHECK(pixel.rasterize == (QStringList{QStringLiteral("layerRasterizeAction"),
                                        QStringLiteral("layerRasterizeLayerStyleAction"), QStringLiteral("-"),
                                        QStringLiteral("layerTraceImageAction")}));
  CHECK(pixel.export_entries.mid(0, 3) == (QStringList{QStringLiteral("layerQuickExportPngAction"),
                                                       QStringLiteral("layerExportAsAction"), QStringLiteral("-")}));
  CHECK(pixel.export_texts.value(3) == QStringLiteral("Duplicate Layer to Document..."));

  const auto text = read_row_menu(window, *layers, QStringLiteral("Title"));
  CHECK(text.shown);
  CHECK(text.rows <= 20);
  CHECK(text.height > 0 && text.height < kLayerMenuMaxHeight);
  std::printf("[INFO] text layer menu: %d rows, %d px\n", text.rows, text.height);
  CHECK(text.texts.contains(QStringLiteral("Warp Text...")));

  const auto folder = read_row_menu(window, *layers, QStringLiteral("Folder"));
  CHECK(folder.shown);
  CHECK(folder.rows <= 19);
  CHECK(folder.height > 0 && folder.height < kLayerMenuMaxHeight);
  CHECK(folder.texts.contains(QStringLiteral("Ungroup Layers")));
  CHECK(folder.export_texts.value(3) == QStringLiteral("Duplicate Group to Document..."));
  CHECK(!folder.submenus.contains(QStringLiteral("layerContextShapeAttributesMenu")));
  CHECK(!pixel.submenus.contains(QStringLiteral("layerContextShapeAttributesMenu")));
  CHECK(!text.submenus.contains(QStringLiteral("layerContextShapeAttributesMenu")));
  // The plural labels (#840).
  CHECK(pixel.texts.contains(QStringLiteral("Layer Styles")));

  // A shape layer adds Edit Shape Appearance... and the Shape Attributes submenu right after Layer
  // Styles (#839: Copy and Paste Shape Attributes only); two shapes add Link Layers, and Combine
  // Shapes and Merge Shapes go in the Merge submenu, so they stay inside the text layer's bound
  // and the height.
  namespace script = patchy::test::ui::scripting_support;
  CHECK(script::run_script(window, QStringLiteral(R"JS(
    var doc = app.activeDocument;
    doc.addShape('Box', {type: 'rectangle', x: 110, y: 10, width: 60, height: 40},
                 {fill: '#ffcc00', stroke: {enabled: true, width: 4, paint: '#102030'}});
    doc.addShape('Box 2', {type: 'ellipse', x: 120, y: 60, width: 50, height: 40}, {fill: '#3070d0'});
  )JS")));
  QApplication::processEvents();
  layers->clearSelection();
  layers->setCurrentItem(require_layer_item(*layers, QStringLiteral("Box")));
  QApplication::processEvents();
  require_action(window, "layerCopyShapeAttributesAction")->trigger();
  const auto shape = read_row_menu(window, *layers, QStringLiteral("Box"), "issue840_shape_layer_menu",
                                   QStringLiteral("layerContextStyleMenu"));
  CHECK(shape.shown);
  CHECK(shape.rows <= 19);
  CHECK(shape.height > 0 && shape.height < kLayerMenuMaxHeight);
  std::printf("[INFO] shape layer menu: %d rows, %d px\n", shape.rows, shape.height);
  const auto styles = shape.submenus.indexOf(QStringLiteral("layerContextStyleMenu"));
  CHECK(styles >= 0 && shape.submenus.value(styles + 1) == QStringLiteral("layerContextShapeAttributesMenu"));
  CHECK(shape.texts.contains(QStringLiteral("Layer Styles")) &&
        shape.texts.contains(QStringLiteral("Shape Attributes")) && !shape.texts.contains(QStringLiteral("Shape")));
  CHECK(shape.shape_attributes == (QStringList{QStringLiteral("layerCopyShapeAttributesAction"),
                                               QStringLiteral("layerPasteShapeAttributesAction")}));
  CHECK(shape.merge_submenus.isEmpty() && !shape.merge.contains(QStringLiteral("pathMergeShapesAction")));
  read_row_menu(window, *layers, QStringLiteral("Box"), "issue839_shape_layer_menu",
                QStringLiteral("layerContextShapeAttributesMenu"));
  require_layer_item(*layers, QStringLiteral("Box 2"))->setSelected(true);
  QApplication::processEvents();
  const auto shapes = read_row_menu(window, *layers, QStringLiteral("Box"), "issue839_two_shapes_menu",
                                    QStringLiteral("layerContextMergeMenu"));
  CHECK(shapes.shown);
  CHECK(shapes.rows <= 20);
  CHECK(shapes.height > 0 && shapes.height < kLayerMenuMaxHeight);
  std::printf("[INFO] two shape layers menu: %d rows, %d px\n", shapes.rows, shapes.height);
  CHECK(!shapes.submenus.contains(QStringLiteral("layerContextCombineShapesMenu")));
  CHECK(shapes.submenus.contains(QStringLiteral("layerContextShapeAttributesMenu")));
  CHECK(shapes.shape_attributes == (QStringList{QStringLiteral("layerCopyShapeAttributesAction"),
                                                QStringLiteral("layerPasteShapeAttributesAction")}));
  // Merge: the four document merges, then Combine Shapes and Merge Shapes (#839).
  CHECK(shapes.merge_submenus == QStringList{QStringLiteral("layerContextCombineShapesMenu")});
  CHECK(shapes.merge.mid(0, 4) == pixel.merge && shapes.merge.value(4) == QStringLiteral("-") &&
        shapes.merge.value(6) == QStringLiteral("pathMergeShapesAction") && shapes.merge.size() == 7);
}

// Layer > Export > Copy CSS (GitHub issue 688): the selected layers as CSS classes on the
// clipboard, from the Layer menu's command, which the row menu's Export submenu shares, and
// the same text from doc.cssForLayers.
void ui_copy_css_copies_selected_layers_as_classes() {
  patchy::ui::MainWindow window;
  window.resize(1366, 728);
  patchy::Document built(200, 120, patchy::PixelFormat::rgba8());
  built.add_layer(solid_layer(built, "Paper", QRect(0, 0, 200, 120), QColor(Qt::white)));
  auto sun = solid_layer(built, "Sun", QRect(40, 20, 50, 50), QColor(240, 180, 40));
  sun.set_opacity(0.5F);
  const auto sun_id = sun.id();
  built.add_layer(std::move(sun));
  window.add_document_session(std::move(built), QStringLiteral("Poster.psd"));
  show_window(window);
  auto* layers = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layers != nullptr);
  if (layers == nullptr) {
    return;
  }
  auto* copy_css = require_action(window, "layerCopyCssAction");
  const QString sun_class = QStringLiteral(".sun {\n"
                                           "  position: absolute;\n"
                                           "  left: 40px;\n"
                                           "  top: 20px;\n"
                                           "  width: 50px;\n"
                                           "  height: 50px;\n"
                                           "  z-index: 2;\n"
                                           "  opacity: 0.5;\n"
                                           "}\n");
  const QString paper_class = QStringLiteral(".paper {\n"
                                             "  position: absolute;\n"
                                             "  left: 0px;\n"
                                             "  top: 0px;\n"
                                             "  width: 200px;\n"
                                             "  height: 120px;\n"
                                             "  z-index: 1;\n"
                                             "}\n");
  const QString header = QStringLiteral("/* Patchy: Poster.psd */\n\n");

  // One selected layer.
  QApplication::clipboard()->clear();
  layers->clearSelection();
  layers->setCurrentItem(require_layer_item(*layers, QStringLiteral("Sun")));
  QApplication::processEvents();
  copy_css->trigger();
  QApplication::processEvents();
  CHECK(QApplication::clipboard()->text() == header + sun_class);
  CHECK(window.statusBar()->currentMessage().startsWith(QStringLiteral("Copied 1 layer")));

  // Two selected layers come in panel order, whichever was picked first.
  layers->clearSelection();
  layers->setCurrentItem(require_layer_item(*layers, QStringLiteral("Paper")));
  require_layer_item(*layers, QStringLiteral("Sun"))->setSelected(true);
  QApplication::processEvents();
  copy_css->trigger();
  QApplication::processEvents();
  CHECK(QApplication::clipboard()->text() == header + sun_class + QStringLiteral("\n") + paper_class);
  CHECK(window.statusBar()->currentMessage().startsWith(QStringLiteral("Copied 2 layer")));

  // The row menu's Export submenu ends with the same command.
  const auto menu = read_row_menu(window, *layers, QStringLiteral("Sun"));
  CHECK(menu.shown);
  CHECK(menu.export_entries == (QStringList{QStringLiteral("layerQuickExportPngAction"),
                                            QStringLiteral("layerExportAsAction"), QStringLiteral("-"),
                                            QStringLiteral("layerContextDuplicateToDocumentAction"),
                                            QStringLiteral("-"), QStringLiteral("layerCopyCssAction")}));
  CHECK(menu.export_texts.value(5) == QStringLiteral("Copy CSS"));

  // Scripts read the same text without the clipboard.
  QApplication::clipboard()->clear();
  namespace script = patchy::test::ui::scripting_support;
  CHECK(script::run_script(window, QStringLiteral(R"JS(
    var doc = app.activeDocument;
    console.log('css=' + JSON.stringify(doc.cssForLayers([doc.findLayer('Sun')])));
    console.log('none=' + JSON.stringify(doc.cssForLayers([])));
    try {
      doc.cssForLayers('Sun');
      console.log('no-throw');
    } catch (error) {
      console.log('threw:' + error.message);
    }
  )JS")));
  CHECK(script::backlog_contains(
      window, QStringLiteral("css=\"/* Patchy: Poster.psd */\\n\\n.sun {\\n  position: absolute;")));
  CHECK(script::backlog_contains(window, QStringLiteral("none=\"\"")));
  CHECK(script::backlog_contains(window, QStringLiteral("threw:cssForLayers needs")));
  CHECK(QApplication::clipboard()->text().isEmpty());

  // A hidden layer gives nothing: the clipboard keeps what it had and the status line says why.
  patchy::ui::MainWindowTestAccess::document(window).find_layer(sun_id)->set_visible(false);
  QApplication::clipboard()->setText(QStringLiteral("kept"));
  layers->clearSelection();
  layers->setCurrentItem(require_layer_item(*layers, QStringLiteral("Sun")));
  QApplication::processEvents();
  copy_css->trigger();
  QApplication::processEvents();
  CHECK(QApplication::clipboard()->text() == QStringLiteral("kept"));
  CHECK(window.statusBar()->currentMessage() ==
        QStringLiteral("Select a visible layer with content to copy as CSS"));
  QApplication::clipboard()->clear();
}

// Copy CSS on layers the real tools made (GitHub issue 688): a rounded rectangle with an inside
// stroke, bold point text and a painted layer, the first two with a drop shadow. Saves the
// document, its CSS and the row menu with Export open for review.
void ui_copy_css_describes_shape_text_and_pixel_layers() {
  namespace script = patchy::test::ui::scripting_support;
  patchy::ui::MainWindow window;
  window.resize(1366, 728);
  patchy::Document built(400, 300, patchy::PixelFormat::rgba8());
  built.add_layer(solid_layer(built, "Paper", QRect(0, 0, 400, 300), QColor(Qt::white)));
  window.add_document_session(std::move(built), QStringLiteral("Card.psd"));
  show_window(window);
  CHECK(script::run_script(window, QStringLiteral(R"JS(
    var doc = app.activeDocument;
    var photo = doc.addLayer('Photo');
    photo.fillRect(250, 40, 100, 80, '#3c78d8');
    doc.addShape('Card', {type: 'roundedRectangle', x: 20, y: 20, width: 200, height: 120, radius: 12},
                 {fill: '#ffcc00', stroke: {enabled: true, width: 4, paint: '#102030', alignment: 'inside'}});
    var title = doc.addTextLayer('Hello CSS', {size: 32, x: 40, y: 180, color: '#c04000', bold: true});
    title.name = 'Title';
  )JS")));
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  patchy::LayerDropShadow shadow;
  shadow.enabled = true;
  shadow.opacity = 0.5F;
  shadow.angle_degrees = 135.0F;
  shadow.distance = 4.2426407F;  // 3 px right, 3 px down
  shadow.size = 4.0F;
  for (const char* name : {"Card", "Title"}) {
    const auto* found = script::layer_named(std::as_const(document), name);
    CHECK(found != nullptr);
    if (found == nullptr) {
      return;
    }
    document.find_layer(found->id())->layer_style().drop_shadows.push_back(shadow);
  }
  patchy::ui::MainWindowTestAccess::refresh_layer_ui(window);
  QApplication::processEvents();
  auto* layers = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layers != nullptr);
  if (layers == nullptr) {
    return;
  }
  layers->clearSelection();
  layers->setCurrentItem(require_layer_item(*layers, QStringLiteral("Card")));
  require_layer_item(*layers, QStringLiteral("Title"))->setSelected(true);
  require_layer_item(*layers, QStringLiteral("Photo"))->setSelected(true);
  QApplication::processEvents();

  QApplication::clipboard()->clear();
  require_action(window, "layerCopyCssAction")->trigger();
  QApplication::processEvents();
  const auto css = QApplication::clipboard()->text();
  QApplication::clipboard()->clear();
  std::printf("[INFO] Copy CSS sample:\n%s\n", css.toUtf8().constData());

  // Panel order: the text on top, then the shape, then the painted layer.
  CHECK(css.startsWith(QStringLiteral("/* Patchy: Card.psd */\n\n.title {\n  position: absolute;\n")));
  const auto* title = script::layer_named(std::as_const(document), "Title");
  const auto runs = title != nullptr ? patchy::psd::text_style_runs_from_layer(*title)
                                     : std::vector<patchy::psd::PsdTextStyleRun>();
  CHECK(!runs.empty());
  if (!runs.empty()) {
    CHECK(css.contains(QStringLiteral("  font-family: \"%1\";\n").arg(QString::fromStdString(runs.front().family))));
  }
  for (const auto* line : {"  font-size: 32px;\n", "  font-weight: bold;\n", "  color: #c04000;\n",
                           "  text-align: left;\n", "  white-space: nowrap;\n",
                           "  text-shadow: 3px 3px 4px rgba(0, 0, 0, 0.5);\n"}) {
    CHECK(css.contains(QLatin1String(line)));
  }
  CHECK(css.contains(QStringLiteral("\n.card {\n"
                                    "  position: absolute;\n"
                                    "  left: 20px;\n"
                                    "  top: 20px;\n"
                                    "  width: 200px;\n"
                                    "  height: 120px;\n"
                                    "  z-index: 3;\n"
                                    "  box-sizing: border-box;\n"
                                    "  background-color: #ffcc00;\n"
                                    "  border: 4px solid #102030;\n"
                                    "  border-radius: 12px;\n"
                                    "  box-shadow: 3px 3px 4px rgba(0, 0, 0, 0.5);\n"
                                    "}\n")));
  CHECK(css.endsWith(QStringLiteral("\n.photo {\n"
                                    "  position: absolute;\n"
                                    "  left: 250px;\n"
                                    "  top: 40px;\n"
                                    "  width: 100px;\n"
                                    "  height: 80px;\n"
                                    "  z-index: 2;\n"
                                    "}\n")));
  CHECK(css.indexOf(QStringLiteral("\n.card {")) < css.indexOf(QStringLiteral("\n.photo {")));

  // For review: the CSS, the document it came from, and the row menu with Export open.
  QDir().mkpath(QStringLiteral("test-artifacts"));
  const auto base = QDir::current().absoluteFilePath(QStringLiteral("test-artifacts/issue688_copy_css_sample"));
  QFile css_file(base + QStringLiteral(".css"));
  CHECK(css_file.open(QIODevice::WriteOnly | QIODevice::Truncate));
  css_file.write(css.toUtf8());
  css_file.close();
  const auto menu = read_row_menu(window, *layers, QStringLiteral("Card"), "issue688_copy_css");
  CHECK(menu.shown);
  CHECK(menu.export_texts.value(5) == QStringLiteral("Copy CSS"));

  // A PSD copy of the document, reopened, gives the same classes: the shape's live box, its
  // stroke, the text runs and the shadows all come back from the file.
  CHECK(script::run_script(window, QStringLiteral(R"JS(
    function classes(d) {
      var text = d.cssForLayers([d.findLayer('Title'), d.findLayer('Card'), d.findLayer('Photo')]);
      return text.split('\n').slice(1).join('\n');  // without the line naming the document
    }
    var first = app.activeDocument;
    if (!first.exportAs('%1.psd')) throw Error('export');
    var before = classes(first);
    var opened = app.open('%1.psd');
    var after = classes(opened);
    console.log('reopened-same=' + (after === before && after.indexOf('.card {') > 0));
    if (after !== before) console.log('reopened=' + JSON.stringify(after));
    opened.close();
  )JS").arg(base)));
  CHECK(script::backlog_contains(window, QStringLiteral("reopened-same=true")));
}

struct ThumbnailMenuSeen {
  QString name;
  QStringList entries;  // separators as "-", submenus by their object name
  QStringList export_entries;
  QStringList display_entries;  // the Thumbnail Display submenu's actions, checked ones marked "*"
};

// Right-clicks `part` of the named row and reads the short thumbnail menu. With `artifact`
// it saves the menu with the `open_submenu` submenu (Export by default) open over the window.
ThumbnailMenuSeen read_thumbnail_menu(patchy::ui::MainWindow& window, QListWidget& layers, const QString& row_name,
                                      const QString& part, const std::string& artifact = std::string(),
                                      const QString& open_submenu = QStringLiteral("layerThumbnailExportMenu"),
                                      const std::string& open_suffix = "_export_open") {
  ThumbnailMenuSeen seen;
  QTimer::singleShot(0, [&] {
    for (auto* widget : QApplication::topLevelWidgets()) {
      auto* menu = qobject_cast<QMenu*>(widget);
      if (menu == nullptr || !menu->isVisible()) {
        continue;
      }
      seen.name = menu->objectName();
      QAction* export_entry = nullptr;
      for (auto* action : menu->actions()) {
        seen.entries.push_back(action->isSeparator() ? QStringLiteral("-")
                                                     : (action->menu() != nullptr ? action->menu()->objectName()
                                                                                  : action->objectName()));
        if (action->menu() != nullptr && action->menu()->objectName() == QStringLiteral("layerThumbnailExportMenu")) {
          seen.export_entries = action_names(*action->menu());
        }
        if (action->menu() != nullptr && action->menu()->objectName() == QStringLiteral("layerThumbnailDisplayMenu")) {
          for (auto* entry : action->menu()->actions()) {
            seen.display_entries << entry->objectName() + (entry->isChecked() ? QStringLiteral("*") : QString());
          }
        }
        if (action->menu() != nullptr && action->menu()->objectName() == open_submenu) {
          export_entry = action;
        }
      }
      if (!artifact.empty() && export_entry != nullptr) {
        save_widget_artifact(artifact, *menu);
        menu->setActiveAction(export_entry);
        QTest::keyClick(menu, Qt::Key_Right);
        QApplication::processEvents();
        auto* submenu = export_entry->menu();
        if (submenu->isVisible()) {
          const auto origin = window.mapToGlobal(QPoint(0, 0));
          QRect crop;
          for (QWidget* popup : {static_cast<QWidget*>(menu), static_cast<QWidget*>(submenu)}) {
            crop = crop.united(QRect(popup->mapToGlobal(QPoint(0, 0)) - origin, popup->size()));
          }
          crop = crop.adjusted(-12, -12, 12, 12);
          QImage shot(crop.size(), QImage::Format_ARGB32_Premultiplied);
          shot.fill(window.palette().color(QPalette::Window));
          {
            QPainter painter(&shot);
            painter.drawPixmap(-crop.topLeft(), window.grab());
            for (QWidget* popup : {static_cast<QWidget*>(menu), static_cast<QWidget*>(submenu)}) {
              painter.drawPixmap(popup->mapToGlobal(QPoint(0, 0)) - origin - crop.topLeft(), popup->grab());
            }
          }
          save_image_artifact(artifact + open_suffix, shot);
          submenu->close();
        }
      }
      menu->close();
      return;
    }
  });
  auto* row = layers.itemWidget(require_layer_item(layers, row_name));
  auto* thumbnail = row != nullptr ? row->findChild<QWidget*>(part) : nullptr;
  CHECK(thumbnail != nullptr);
  if (thumbnail != nullptr) {
    const auto local = thumbnail->rect().center();
    QContextMenuEvent event(QContextMenuEvent::Mouse, local, thumbnail->mapToGlobal(local));
    QApplication::sendEvent(thumbnail, &event);
  }
  QApplication::processEvents();
  return seen;
}

// The pixel, layer mask and vector mask thumbnails' own menus carry the same Export submenu
// (#462), before the Thumbnail Size and Thumbnail Display submenus (#481) on every one.
void ui_layer_thumbnail_menu_offers_layer_export() {
  patchy::ui::MainWindow window;
  patchy::Document built(80, 60, patchy::PixelFormat::rgba8());
  built.add_layer(solid_layer(built, "Paper", QRect(0, 0, 80, 60), QColor(Qt::white)));
  built.add_layer(solid_layer(built, "Spot", QRect(10, 10, 20, 20), QColor(200, 40, 40)));
  auto masked = solid_layer(built, "Masked", QRect(0, 0, 80, 60), QColor(40, 160, 60));
  patchy::PixelBuffer mask(80, 60, patchy::PixelFormat::gray8());
  for (int y = 0; y < mask.height(); ++y) {
    auto row = mask.row(y);
    std::fill(row.begin(), row.end(), y < 30 ? std::uint8_t{255} : std::uint8_t{0});
  }
  masked.set_mask(patchy::LayerMask{patchy::Rect{0, 0, 80, 60}, std::move(mask), 0, false});
  built.add_layer(std::move(masked));
  auto vector_masked = solid_layer(built, "Vector Masked", QRect(40, 30, 30, 20), QColor(40, 60, 200));
  vector_masked.set_vector_mask(patchy::LayerVectorMask{});
  built.add_layer(std::move(vector_masked));
  window.add_document_session(std::move(built), QStringLiteral("Thumbnail Export"));
  show_window(window);
  auto* layers = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layers != nullptr);
  if (layers == nullptr) {
    return;
  }
  const QStringList both_actions{QStringLiteral("layerQuickExportPngAction"), QStringLiteral("layerExportAsAction")};
  // A mask thumbnail's entries export the mask itself: the menu's own actions.
  const QStringList mask_actions{QStringLiteral("layerMaskQuickExportPngAction"),
                                 QStringLiteral("layerMaskExportAsAction")};
  // A mask thumbnail's menu ends with Export, then the thumbnail view submenus (#481).
  const QStringList mask_tail{QStringLiteral("-"), QStringLiteral("layerThumbnailExportMenu"), QStringLiteral("-"),
                              QStringLiteral("layerThumbnailSizeMenu"), QStringLiteral("layerThumbnailDisplayMenu")};

  auto seen = read_thumbnail_menu(window, *layers, QStringLiteral("Spot"), QStringLiteral("layerContentThumbnail"),
                                  "issue462_thumbnail_menu");
  CHECK(seen.name == QStringLiteral("layerThumbnailMenu"));
  CHECK(seen.entries.mid(4) == (QStringList{QStringLiteral("-"), QStringLiteral("layerThumbnailExportMenu"),
                                            QStringLiteral("-"), QStringLiteral("layerThumbnailSizeMenu"),
                                            QStringLiteral("layerThumbnailDisplayMenu")}));
  CHECK(seen.export_entries == both_actions);
  // The thumbnail bounds pair sits in its own submenu under Thumbnail Size (#481), the current
  // setting checked.
  seen = read_thumbnail_menu(window, *layers, QStringLiteral("Spot"), QStringLiteral("layerContentThumbnail"),
                             "issue481_thumbnail_menu", QStringLiteral("layerThumbnailDisplayMenu"), "_display_open");
  const auto zoomed = patchy::ui::app_settings().value(QStringLiteral("view/zoomLayerThumbnailsToContent"), true).toBool();
  CHECK(seen.display_entries ==
        (QStringList{QStringLiteral("layerThumbnailBoundsLayerAction") + (zoomed ? QStringLiteral("*") : QString()),
                     QStringLiteral("layerThumbnailBoundsDocumentAction") + (zoomed ? QString() : QStringLiteral("*"))}));

  seen = read_thumbnail_menu(window, *layers, QStringLiteral("Masked"), QStringLiteral("layerMaskThumbnail"),
                             "issue462_mask_thumbnail_menu");
  CHECK(seen.name == QStringLiteral("layerMaskThumbnailMenu"));
  CHECK(seen.entries.size() >= 5 && seen.entries.mid(seen.entries.size() - 5) == mask_tail);
  CHECK(seen.export_entries == mask_actions);

  seen = read_thumbnail_menu(window, *layers, QStringLiteral("Vector Masked"),
                             QStringLiteral("layerVectorMaskThumbnail"));
  CHECK(seen.name == QStringLiteral("layerVectorMaskThumbnailMenu"));
  CHECK(seen.entries.size() >= 5 && seen.entries.mid(seen.entries.size() - 5) == mask_tail);
  CHECK(seen.export_entries == mask_actions);
}

// A document for the export tests: a small red layer with a Unicode name, the same name
// again, a name with characters files cannot hold, a group of two dots (exported as its
// composite) and an empty layer.
struct ExportFixture {
  patchy::LayerId red{0};
  patchy::LayerId red_again{0};
  patchy::LayerId slashed{0};
  patchy::LayerId group{0};
  patchy::LayerId empty{0};
};

ExportFixture add_export_document(patchy::ui::MainWindow& window, const std::string& red_name) {
  ExportFixture ids;
  patchy::Document built(64, 48, patchy::PixelFormat::rgba8());
  auto red = solid_layer(built, red_name, QRect(5, 7, 10, 6), QColor(220, 20, 20));
  ids.red = red.id();
  built.add_layer(std::move(red));
  auto again = solid_layer(built, red_name, QRect(40, 30, 3, 5), QColor(20, 20, 220));
  ids.red_again = again.id();
  built.add_layer(std::move(again));
  auto slashed = solid_layer(built, "a/b:c?", QRect(0, 0, 2, 2), QColor(20, 200, 20));
  ids.slashed = slashed.id();
  built.add_layer(std::move(slashed));
  patchy::Layer group(built.allocate_layer_id(), "Dots", patchy::LayerKind::Group);
  ids.group = group.id();
  group.add_child(solid_layer(built, "Dot A", QRect(20, 20, 4, 4), QColor(10, 10, 10)));
  group.add_child(solid_layer(built, "Dot B", QRect(30, 24, 4, 4), QColor(250, 250, 250)));
  built.add_layer(std::move(group));
  patchy::Layer empty(built.allocate_layer_id(), "Empty", clear_pixels(64, 48));
  ids.empty = empty.id();
  built.add_layer(std::move(empty));
  window.add_document_session(std::move(built), QStringLiteral("Layer Export"));
  QApplication::processEvents();
  return ids;
}

// Accepts the named file dialog with `path` once it is up (exec_dialog nests a loop).
void accept_file_dialog_later(const QString& object_name, const QString& path, bool& seen,
                              const std::function<void(QFileDialog&)>& inspect = {}) {
  QTimer::singleShot(0, guarded([object_name, path, &seen, inspect] {
    auto* dialog = qobject_cast<QFileDialog*>(find_top_level_dialog(object_name));
    CHECK(dialog != nullptr);
    if (dialog == nullptr) {
      return;
    }
    seen = true;
    if (inspect) {
      inspect(*dialog);
    }
    if (dialog->fileMode() == QFileDialog::Directory) {
      dialog->setDirectory(path);
    }
    select_save_dialog_type_for(*dialog, path);
    dialog->selectFile(path);
    static_cast<QDialog*>(dialog)->accept();  // QFileDialog::accept is protected
  }));
}

QImage read_png(const QString& path) {
  QImage image(path, "PNG");
  return image.convertToFormat(QImage::Format_ARGB32);
}

void ui_layer_quick_export_png_writes_trimmed_named_files() {
  using patchy::test::kUnicodePathStems;
  const auto stem = QString::fromStdString(patchy::test::utf8_string(kUnicodePathStems[0]));
  const auto folder = patchy::ui::to_qstring(
      std::filesystem::absolute(patchy::test::unicode_artifact_dir(u8"layer-quick-export")));
  patchy::ui::MainWindow window;
  const auto ids = add_export_document(window, patchy::test::utf8_string(kUnicodePathStems[0]) + " red");
  show_window(window);

  // Several layers: one folder pick, a file per layer named after it.
  patchy::ui::MainWindowTestAccess::select_layers(window, {ids.red, ids.red_again, ids.slashed, ids.group, ids.empty},
                                                  ids.red);
  QApplication::processEvents();
  bool saw_folder_dialog = false;
  accept_file_dialog_later(QStringLiteral("layerQuickExportFolderDialog"), folder, saw_folder_dialog);
  require_action(window, "layerQuickExportPngAction")->trigger();
  QApplication::processEvents();
  CHECK(saw_folder_dialog);

  const QDir directory(folder);
  // Files follow the panel order, top first: the upper of the two same-named layers keeps the
  // plain name.
  const auto upper = read_png(directory.filePath(stem + QStringLiteral(" red.png")));
  CHECK(upper.size() == QSize(3, 5));
  CHECK(upper.pixelColor(1, 1) == QColor(20, 20, 220));
  const auto lower = read_png(directory.filePath(stem + QStringLiteral(" red 2.png")));
  CHECK(lower.size() == QSize(10, 6));
  CHECK(lower.pixelColor(0, 0) == QColor(220, 20, 20));
  CHECK(lower.pixelColor(9, 5) == QColor(220, 20, 20));
  CHECK(read_png(directory.filePath(QStringLiteral("a_b_c_.png"))).size() == QSize(2, 2));
  // The group as its composite, trimmed to both dots.
  const auto group = read_png(directory.filePath(QStringLiteral("Dots.png")));
  CHECK(group.size() == QSize(14, 8));
  CHECK(group.pixelColor(0, 0) == QColor(10, 10, 10));
  CHECK(group.pixelColor(13, 7) == QColor(250, 250, 250));
  CHECK(qAlpha(group.pixel(13, 0)) == 0);
  // The empty layer writes nothing and the status bar says it was skipped.
  CHECK(!QFileInfo::exists(directory.filePath(QStringLiteral("Empty.png"))));
  CHECK(directory.entryList(QDir::Files).size() == 4);
  const auto message = window.statusBar()->currentMessage();
  CHECK(message.contains(QStringLiteral("Exported 4 layers")) && message.contains(QStringLiteral("skipped")));
  CHECK(QDir(patchy::ui::app_settings().value(QStringLiteral("layerExport/lastFolder")).toString()) == directory);

  // One layer: a save dialog in the remembered folder with the layer's name filled in.
  patchy::ui::MainWindowTestAccess::select_layers(window, {ids.group}, ids.group);
  QApplication::processEvents();
  bool saw_save_dialog = false;
  QString suggested;
  QString suggested_folder;
  const auto single = directory.filePath(stem + QStringLiteral(" single.png"));
  accept_file_dialog_later(QStringLiteral("layerQuickExportFileDialog"), single, saw_save_dialog,
                           [&](QFileDialog& dialog) {
                             const auto selected = dialog.selectedFiles();
                             suggested = selected.isEmpty() ? QString() : QFileInfo(selected.front()).fileName();
                             suggested_folder = dialog.directory().absolutePath();
                           });
  require_action(window, "layerQuickExportPngAction")->trigger();
  QApplication::processEvents();
  CHECK(saw_save_dialog);
  CHECK(suggested == QStringLiteral("Dots.png"));
  CHECK(QDir(suggested_folder) == directory);
  CHECK(read_png(single).size() == QSize(14, 8));

  // An empty layer alone asks nothing and writes nothing.
  patchy::ui::MainWindowTestAccess::select_layers(window, {ids.empty}, ids.empty);
  QApplication::processEvents();
  QTimer::singleShot(0, guarded([] {
    if (auto* dialog = find_top_level_dialog(QStringLiteral("layerQuickExportFileDialog")); dialog != nullptr) {
      CHECK(false);
      dialog->reject();
    }
  }));
  require_action(window, "layerQuickExportPngAction")->trigger();
  QApplication::processEvents();
  CHECK(find_top_level_dialog(QStringLiteral("layerQuickExportFileDialog")) == nullptr);
  CHECK(directory.entryList(QDir::Files).size() == 5);
}

// Export As...: the save dialog picks the format and the Export Options dialog its options.
// It keeps the canvas size unless Trim is ticked there.
void ui_layer_export_as_uses_chosen_format_and_options() {
  const auto folder = patchy::ui::to_qstring(
      std::filesystem::absolute(patchy::test::unicode_artifact_dir(u8"layer-export-as")));
  patchy::ui::MainWindow window;
  const auto ids = add_export_document(window, "Red");
  show_window(window);
  const QDir directory(folder);
  const auto run = [&](const std::vector<patchy::LayerId>& selection, const QString& typed,
                       const QString& options_dialog, bool trim) {
    patchy::ui::MainWindowTestAccess::select_layers(window, selection, selection.front());
    QApplication::processEvents();
    bool saw_save_dialog = false;
    bool saw_options = false;
    accept_file_dialog_later(QStringLiteral("layerExportAsFileDialog"), directory.filePath(typed), saw_save_dialog);
    // The options dialog comes up after the save dialog's loop ends.
    QTimer poll;
    QObject::connect(&poll, &QTimer::timeout, [&] {
      auto* options = find_top_level_dialog(options_dialog);
      if (options == nullptr || !options->isVisible()) {
        return;
      }
      poll.stop();
      saw_options = true;
      auto* trim_check = options->findChild<QCheckBox*>(QStringLiteral("exportTrimCheck"));
      CHECK(trim_check != nullptr);
      if (trim_check != nullptr) {
        trim_check->setChecked(trim);
      }
      auto* buttons = options->findChild<QDialogButtonBox*>();
      CHECK(buttons != nullptr);
      if (buttons != nullptr) {
        buttons->button(QDialogButtonBox::Ok)->click();
      } else {
        options->reject();
      }
    });
    poll.start(10);
    require_action(window, "layerExportAsAction")->trigger();
    QApplication::processEvents();
    poll.stop();
    CHECK(saw_save_dialog);
    CHECK(saw_options);
  };

  // Two layers as BMP at the canvas size, each named after its layer.
  run({ids.red, ids.group}, QStringLiteral("anything.bmp"), QStringLiteral("bmpSaveOptionsDialog"), false);
  const QImage red(directory.filePath(QStringLiteral("Red.bmp")));
  CHECK(red.size() == QSize(64, 48));
  CHECK(red.pixelColor(6, 8) == QColor(220, 20, 20));
  CHECK(QImage(directory.filePath(QStringLiteral("Dots.bmp"))).size() == QSize(64, 48));
  CHECK(!QFileInfo::exists(directory.filePath(QStringLiteral("anything.bmp"))));

  // One layer takes the typed name; Trim in the options trims it.
  run({ids.red}, QStringLiteral("typed.png"), QStringLiteral("exportScaleOptionsDialog"), true);
  CHECK(read_png(directory.filePath(QStringLiteral("typed.png"))).size() == QSize(10, 6));
  auto settings = patchy::ui::app_settings();
  settings.setValue(QStringLiteral("saveOptions/exportTrim"), false);
}

// A layer whose 20x20 vector mask square spans (10, 10) to (30, 30).
patchy::LayerVectorMask square_vector_mask() {
  patchy::LiveShapeParams params;
  params.kind = patchy::LiveShapeKind::Rectangle;
  params.left = 10;
  params.top = 10;
  params.right = 30;
  params.bottom = 30;
  params.index = 0;
  patchy::populate_live_shape_box_corners(params);
  patchy::LayerVectorMask mask;
  mask.path.subpaths = patchy::generate_live_shape_subpaths(params);
  return mask;
}

// Right-clicks `part` of the named row and picks `action_name` in its Export submenu.
void pick_thumbnail_export_entry(QListWidget& layers, const QString& row_name, const QString& part,
                                 const QString& action_name, bool& picked) {
  QTimer::singleShot(0, guarded([&layers, action_name, &picked] {
    static_cast<void>(layers);
    for (auto* widget : QApplication::topLevelWidgets()) {
      auto* menu = qobject_cast<QMenu*>(widget);
      if (menu == nullptr || !menu->isVisible()) {
        continue;
      }
      auto* export_menu = menu->findChild<QMenu*>(QStringLiteral("layerThumbnailExportMenu"));
      QAction* entry = nullptr;
      for (auto* action : export_menu != nullptr ? export_menu->actions() : QList<QAction*>{}) {
        if (action->objectName() == action_name) {
          entry = action;
        }
      }
      CHECK(entry != nullptr);
      if (entry == nullptr) {
        menu->close();
        return;
      }
      picked = true;
      menu->setActiveAction(export_menu->menuAction());
      QTest::keyClick(menu, Qt::Key_Right);
      QApplication::processEvents();
      export_menu->setActiveAction(entry);
      QTest::keyClick(export_menu, Qt::Key_Return);
      return;
    }
  }));
  auto* row = layers.itemWidget(require_layer_item(layers, row_name));
  auto* thumbnail = row != nullptr ? row->findChild<QWidget*>(part) : nullptr;
  CHECK(thumbnail != nullptr);
  if (thumbnail != nullptr) {
    const auto local = thumbnail->rect().center();
    QContextMenuEvent event(QContextMenuEvent::Mouse, local, thumbnail->mapToGlobal(local));
    QApplication::sendEvent(thumbnail, &event);
  }
  QApplication::processEvents();
}

// Accepts the named file dialog with `path` whenever it comes up (polls, so it also catches a
// dialog opened from a menu's own event loop).
struct FileDialogAcceptor {
  QTimer poll;
  bool seen{false};
  QString suggested;  // the file name the dialog showed
  int polls{0};

  FileDialogAcceptor(const QString& object_name, const QString& path) {
    QObject::connect(&poll, &QTimer::timeout, [this, object_name, path] {
      auto* dialog = qobject_cast<QFileDialog*>(find_top_level_dialog(object_name));
      if (dialog == nullptr || !dialog->isVisible()) {
        // Some other dialog (or none) for 5 s: close it so a wrong flow fails instead of hanging.
        if (++polls > 500) {
          poll.stop();
          if (auto* modal = QApplication::activeModalWidget(); modal != nullptr) {
            std::printf("[INFO] unexpected modal dialog: %s\n", qPrintable(modal->objectName()));
            modal->close();
          }
        }
        return;
      }
      poll.stop();
      seen = true;
      const auto selected = dialog->selectedFiles();
      suggested = selected.isEmpty() ? QString() : QFileInfo(selected.front()).fileName();
      if (dialog->fileMode() == QFileDialog::Directory) {
        dialog->setDirectory(path);
      }
      select_save_dialog_type_for(*dialog, path);
      dialog->selectFile(path);
      // selectFile leaves the name box alone while it has focus (it does on macOS), and accept
      // reads that box: put the path there directly.
      if (auto* name_edit = dialog->findChild<QLineEdit*>(QStringLiteral("fileNameEdit")); name_edit != nullptr) {
        name_edit->setText(path);
      }
      static_cast<QDialog*>(dialog)->accept();  // QFileDialog::accept is protected
    });
    poll.start(10);
  }
};

// Export from a mask thumbnail writes the mask itself (#462 follow-up): a canvas-size 8-bit
// grayscale PNG, untrimmed, white where it reveals, the default color outside the raster
// mask's rect, a vector mask's path coverage (inside white, outside black); several selected
// layers write one mask each and skip a layer without that mask.
void ui_layer_mask_thumbnail_export_writes_the_mask() {
  using patchy::test::kUnicodePathStems;
  const auto stem = QString::fromStdString(patchy::test::utf8_string(kUnicodePathStems[1]));
  const auto folder = patchy::ui::to_qstring(
      std::filesystem::absolute(patchy::test::unicode_artifact_dir(u8"layer-mask-export")));
  const QDir directory(folder);
  patchy::ui::MainWindow window;
  patchy::Document built(64, 48, patchy::PixelFormat::rgba8());
  // A small red patch whose raster mask covers (8, 4) to (40, 24): black on its left half,
  // 200 on its right half, white (the default color) outside it.
  auto masked = solid_layer(built, patchy::test::utf8_string(kUnicodePathStems[1]), QRect(20, 10, 6, 6),
                            QColor(220, 20, 20));
  patchy::PixelBuffer mask(32, 20, patchy::PixelFormat::gray8());
  for (int y = 0; y < mask.height(); ++y) {
    for (int x = 0; x < mask.width(); ++x) {
      *mask.pixel(x, y) = x < 16 ? std::uint8_t{0} : std::uint8_t{200};
    }
  }
  masked.set_mask(patchy::LayerMask{patchy::Rect{8, 4, 32, 20}, std::move(mask), 255, false});
  const auto masked_id = masked.id();
  built.add_layer(std::move(masked));
  auto plain = solid_layer(built, "Plain", QRect(0, 0, 8, 8), QColor(20, 200, 20));
  const auto plain_id = plain.id();
  built.add_layer(std::move(plain));
  auto shaped = solid_layer(built, "Shaped", QRect(0, 0, 64, 48), QColor(20, 20, 220));
  shaped.set_vector_mask(square_vector_mask());
  patchy::update_vector_mask_raster(shaped, patchy::Rect{0, 0, 64, 48});
  const auto shaped_id = shaped.id();
  built.add_layer(std::move(shaped));
  auto framed = solid_layer(built, "Framed", QRect(0, 0, 64, 48), QColor(200, 200, 20));
  framed.set_vector_mask(square_vector_mask());
  patchy::update_vector_mask_raster(framed, patchy::Rect{0, 0, 64, 48});
  const auto framed_id = framed.id();
  built.add_layer(std::move(framed));
  window.add_document_session(std::move(built), QStringLiteral("Mask Export"));
  show_window(window);
  auto* layers = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layers != nullptr);
  if (layers == nullptr) {
    return;
  }

  // One layer: the save dialog suggests "<layer> mask"; the PNG is the whole mask.
  patchy::ui::MainWindowTestAccess::select_layers(window, {masked_id}, masked_id);
  QApplication::processEvents();
  const auto single = directory.filePath(stem + QStringLiteral(" single.png"));
  {
    FileDialogAcceptor accept(QStringLiteral("layerQuickExportFileDialog"), single);
    bool picked = false;
    pick_thumbnail_export_entry(*layers, stem, QStringLiteral("layerMaskThumbnail"),
                                QStringLiteral("layerMaskQuickExportPngAction"), picked);
    process_events_until([&] { return accept.seen && QFileInfo::exists(single); });
    CHECK(picked);
    CHECK(accept.seen);
    CHECK(accept.suggested == stem + QStringLiteral(" mask.png"));
  }
  const QImage raster(single, "PNG");
  CHECK(raster.size() == QSize(64, 48));
  CHECK(raster.format() == QImage::Format_Grayscale8);
  CHECK(raster.isGrayscale());
  CHECK(qGray(raster.pixel(2, 2)) == 255);    // outside the rect: the default color
  CHECK(qGray(raster.pixel(10, 10)) == 0);    // the black half
  CHECK(qGray(raster.pixel(30, 10)) == 200);  // the 200 half
  CHECK(qGray(raster.pixel(60, 40)) == 255);
  save_image_artifact("issue462_mask_export", raster);
  if (auto* panel = layers->parentWidget(); panel != nullptr) {
    save_widget_artifact("issue462_mask_export_panel", *panel);
  }

  // Several layers from the vector mask menu: one file per vector mask, the two layers without
  // one skipped.
  patchy::ui::MainWindowTestAccess::select_layers(window, {masked_id, plain_id, shaped_id, framed_id}, shaped_id);
  QApplication::processEvents();
  {
    FileDialogAcceptor accept(QStringLiteral("layerQuickExportFolderDialog"), folder);
    bool picked = false;
    pick_thumbnail_export_entry(*layers, QStringLiteral("Shaped"), QStringLiteral("layerVectorMaskThumbnail"),
                                QStringLiteral("layerMaskQuickExportPngAction"), picked);
    process_events_until([&] {
      return accept.seen && QFileInfo::exists(directory.filePath(QStringLiteral("Shaped vector mask.png")));
    });
    CHECK(picked);
    CHECK(accept.seen);
  }
  const QImage vector(directory.filePath(QStringLiteral("Shaped vector mask.png")), "PNG");
  CHECK(vector.size() == QSize(64, 48));
  CHECK(vector.format() == QImage::Format_Grayscale8);
  CHECK(qGray(vector.pixel(20, 20)) == 255);  // inside the square
  CHECK(qGray(vector.pixel(2, 2)) == 0);      // outside it
  CHECK(qGray(vector.pixel(50, 40)) == 0);
  CHECK(QImage(directory.filePath(QStringLiteral("Framed vector mask.png")), "PNG").size() == QSize(64, 48));
  // The two layers without a vector mask are skipped and the status bar says so.
  CHECK(!QFileInfo::exists(directory.filePath(stem + QStringLiteral(" vector mask.png"))));
  CHECK(!QFileInfo::exists(directory.filePath(QStringLiteral("Plain vector mask.png"))));
  const auto message = window.statusBar()->currentMessage();
  CHECK(message.contains(QStringLiteral("Exported 2 masks")) && message.contains(QStringLiteral("2 layers")));

  // The pixel thumbnail menu keeps exporting the layer as composited and trimmed: of the 6x6
  // patch at (20, 10), only the two columns over the mask's 200 half show.
  patchy::ui::MainWindowTestAccess::select_layers(window, {masked_id}, masked_id);
  QApplication::processEvents();
  const auto layer_file = directory.filePath(QStringLiteral("layer.png"));
  {
    FileDialogAcceptor accept(QStringLiteral("layerQuickExportFileDialog"), layer_file);
    bool picked = false;
    pick_thumbnail_export_entry(*layers, stem, QStringLiteral("layerContentThumbnail"),
                                QStringLiteral("layerQuickExportPngAction"), picked);
    process_events_until([&] { return accept.seen && QFileInfo::exists(layer_file); });
    CHECK(picked);
  }
  const auto composited = read_png(layer_file);
  CHECK(composited.size() == QSize(2, 6));
  CHECK(qAlpha(composited.pixel(0, 0)) == 200);
}

// With thumbnails zoomed to content (the default), the layer and vector mask previews frame
// the mask itself, not the layer's pixels (#462 follow-up): a canvas-size mask keeps the
// document's shape beside a small layer's square tile, and a vector mask shows the canvas.
void ui_layer_mask_thumbnails_frame_the_mask() {
  SettingsValueRestorer restore_zoom(QStringLiteral("view/zoomLayerThumbnailsToContent"));
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("view/zoomLayerThumbnailsToContent"), true);
    settings.sync();
  }
  patchy::ui::MainWindow window;
  patchy::Document built(160, 40, patchy::PixelFormat::rgba8());
  auto blob = solid_layer(built, "Blob", QRect(10, 10, 20, 20), QColor(220, 20, 20));
  patchy::PixelBuffer mask(160, 40, patchy::PixelFormat::gray8());
  mask.clear(255);
  for (int y = 0; y < 40; ++y) {
    for (int x = 100; x < 160; ++x) {
      *mask.pixel(x, y) = 0;
    }
  }
  blob.set_mask(patchy::LayerMask{patchy::Rect{0, 0, 160, 40}, std::move(mask), 255, false});
  built.add_layer(std::move(blob));
  auto strip = solid_layer(built, "Strip", QRect(0, 0, 160, 10), QColor(20, 20, 220));
  strip.set_vector_mask(square_vector_mask());
  patchy::update_vector_mask_raster(strip, patchy::Rect{0, 0, 160, 40});
  built.add_layer(std::move(strip));
  window.add_document_session(std::move(built), QStringLiteral("Mask Thumbnails"));
  show_window(window);
  auto* layers = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layers != nullptr);
  if (layers == nullptr) {
    return;
  }
  const auto pixmap = [layers](const QString& row_name, const QString& part) {
    auto* row = layers->itemWidget(require_layer_item(*layers, row_name));
    auto* label = row != nullptr ? row->findChild<QLabel*>(part) : nullptr;
    CHECK(label != nullptr);
    return label != nullptr ? label->pixmap(Qt::ReturnByValue) : QPixmap();
  };
  if (auto* panel = layers->parentWidget(); panel != nullptr) {
    save_widget_artifact("issue462_mask_thumbnails", *panel);
  }
  // The 20x20 blob zooms to a square tile; its canvas-size mask keeps the canvas's 4:1 shape
  // and shows the black right part that lies outside the blob.
  CHECK(pixmap(QStringLiteral("Blob"), QStringLiteral("layerContentThumbnail")).size() == QSize(28, 28));
  const auto mask_image = pixmap(QStringLiteral("Blob"), QStringLiteral("layerMaskThumbnail")).toImage();
  CHECK(mask_image.size() == QSize(28, 7));
  CHECK(qGray(mask_image.pixel(4, 3)) == 255);
  CHECK(qGray(mask_image.pixel(24, 3)) == 0);
  // The strip's pixels zoom to a 16:1 tile; its vector mask shows the whole canvas: the white
  // square at the left, black elsewhere.
  const auto vector_image = pixmap(QStringLiteral("Strip"), QStringLiteral("layerVectorMaskThumbnail")).toImage();
  CHECK(vector_image.size() == QSize(28, 7));
  CHECK(qGray(vector_image.pixel(3, 3)) > 200);
  CHECK(qGray(vector_image.pixel(20, 3)) == 0);
}

// A mask that reads differently outside its stored rect shows some of that outside (GitHub
// issue 889): a mask made from a selection is all white inside its rect, so the rect alone was a
// plain white tile. The margin stays inside the canvas and visible on the smallest tile.
void ui_layer_mask_thumbnail_shows_the_area_around_a_selection_mask() {
  SettingsValueRestorer restore_zoom(QStringLiteral("view/zoomLayerThumbnailsToContent"));
  SettingsValueRestorer restore_size{QString::fromLatin1(patchy::ui::kLayerThumbnailSizeSettingsKey)};
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("view/zoomLayerThumbnailsToContent"), true);
    settings.setValue(QLatin1String(patchy::ui::kLayerThumbnailSizeSettingsKey), QStringLiteral("medium"));
    settings.sync();
  }
  patchy::ui::MainWindow window;
  patchy::Document built(400, 300, patchy::PixelFormat::rgba8());
  const auto add = [&built](const char* name, patchy::Rect rect, std::uint8_t value, std::uint8_t default_color,
                            bool ellipse = false) {
    auto layer = solid_layer(built, name, QRect(0, 0, 400, 300), QColor(220, 60, 40));
    patchy::PixelBuffer pixels(rect.width, rect.height, patchy::PixelFormat::gray8());
    pixels.clear(value);
    if (ellipse) {
      for (int y = 0; y < rect.height; ++y) {
        for (int x = 0; x < rect.width; ++x) {
          const double dx = (x + 0.5) / rect.width * 2.0 - 1.0;
          const double dy = (y + 0.5) / rect.height * 2.0 - 1.0;
          *pixels.pixel(x, y) = dx * dx + dy * dy <= 1.0 ? value : default_color;
        }
      }
    }
    layer.set_mask(patchy::LayerMask{rect, std::move(pixels), default_color, false});
    built.add_layer(std::move(layer));
  };
  add("Middle", patchy::Rect{120, 90, 160, 100}, 255, 0);
  add("Corner", patchy::Rect{0, 0, 160, 100}, 255, 0);
  add("Band", patchy::Rect{0, 100, 400, 60}, 255, 0);
  add("Hairline", patchy::Rect{200, 20, 1, 240}, 255, 0);
  add("Edge Line", patchy::Rect{0, 20, 1, 240}, 255, 0);
  add("Ellipse", patchy::Rect{100, 60, 200, 160}, 255, 0, true);
  add("Hidden", patchy::Rect{120, 90, 160, 100}, 0, 255);
  add("Reveal", patchy::Rect{0, 0, 400, 300}, 255, 255);
  add("Whole", patchy::Rect{0, 0, 400, 300}, 255, 0);
  add("Uniform", patchy::Rect{120, 90, 160, 100}, 255, 255);
  window.add_document_session(std::move(built), QStringLiteral("Mask Margins"));
  show_window(window);
  auto* layers = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layers != nullptr);
  if (layers == nullptr) {
    return;
  }
  const auto tile = [layers](const char* row_name) {
    auto* row = layers->itemWidget(require_layer_item(*layers, QString::fromLatin1(row_name)));
    auto* label = row != nullptr ? row->findChild<QLabel*>(QStringLiteral("layerMaskThumbnail")) : nullptr;
    CHECK(label != nullptr);
    return label != nullptr ? label->pixmap(Qt::ReturnByValue).toImage() : QImage();
  };
  // Inside the one-pixel frame the tile always has: how many pixels read black and white, and
  // the gray just inside each side.
  struct Reading {
    int black{0};
    int white{0};
    int left{-1};
    int top{-1};
    int right{-1};
    int bottom{-1};
  };
  const auto read = [&tile](const char* name) {
    const auto image = tile(name);
    Reading reading;
    if (image.width() < 3 || image.height() < 3) {
      return reading;
    }
    for (int y = 1; y < image.height() - 1; ++y) {
      for (int x = 1; x < image.width() - 1; ++x) {
        const auto gray = qGray(image.pixel(x, y));
        reading.black += gray == 0 ? 1 : 0;
        reading.white += gray == 255 ? 1 : 0;
      }
    }
    reading.left = qGray(image.pixel(1, image.height() / 2));
    reading.right = qGray(image.pixel(image.width() - 2, image.height() / 2));
    reading.top = qGray(image.pixel(image.width() / 2, 1));
    reading.bottom = qGray(image.pixel(image.width() / 2, image.height() - 2));
    return reading;
  };
  for (const char* size : {"layerThumbnailSizeLargeAction", "layerThumbnailSizeMediumAction",
                           "layerThumbnailSizeSmallAction"}) {
    require_action(window, size)->trigger();
    QApplication::processEvents();
    if (auto* panel = layers->parentWidget(); panel != nullptr) {
      save_widget_artifact(std::string("issue889_mask_thumbnails_") + size, *panel);
    }
    // A rectangle in the middle: black on all four sides, still most of the tile.
    const auto middle = read("Middle");
    CHECK(middle.left == 0 && middle.right == 0 && middle.top == 0 && middle.bottom == 0);
    CHECK(middle.white > middle.black);
    // Against the canvas corner: the margin only on the sides that have canvas beyond them.
    const auto corner = read("Corner");
    CHECK(corner.left == 255 && corner.top == 255 && corner.right == 0 && corner.bottom == 0);
    const auto band = read("Band");
    CHECK(band.left == 255 && band.right == 255 && band.top == 0 && band.bottom == 0);
    // A hairline keeps a white line with black beside it.
    const auto hairline = read("Hairline");
    CHECK(hairline.white > 0 && hairline.black > 0 && hairline.left == 0 && hairline.right == 0);
    // Against the canvas edge the line sits beside the tile's frame, black on the other side.
    const auto edge_line = read("Edge Line");
    CHECK(edge_line.white > 0 && edge_line.black > 0 && edge_line.left == 255 && edge_line.right == 0);
    const auto ellipse = read("Ellipse");
    CHECK(ellipse.left == 0 && ellipse.right == 0 && ellipse.top == 0 && ellipse.bottom == 0);
    CHECK(ellipse.white > ellipse.black);
    const auto hidden = read("Hidden");
    CHECK(hidden.left == 255 && hidden.right == 255 && hidden.top == 255 && hidden.bottom == 255);
    CHECK(hidden.black > hidden.white);
    // Nothing differs outside these: a plain tile, as before.
    for (const char* plain : {"Reveal", "Whole", "Uniform"}) {
      CHECK(read(plain).black == 0 && read(plain).white > 0);
    }
  }
  // The tile the panel keeps (refreshed after a move) frames the mask the same way.
  require_action(window, "layerThumbnailSizeMediumAction")->trigger();
  QApplication::processEvents();
  auto& doc = patchy::ui::MainWindowTestAccess::document(window);
  for (auto& layer : doc.layers()) {
    if (layer.name() == "Corner") {
      layer.translate_linked_mask(100, 80);
    }
  }
  patchy::ui::MainWindowTestAccess::refresh_layer_ui(window);
  QApplication::processEvents();
  const auto moved = read("Corner");
  CHECK(moved.left == 0 && moved.top == 0 && moved.right == 0 && moved.bottom == 0);
}

// The row menu's New submenu has New Fill Layer above New Adjustment Layer, with the entries of
// Layer > New Fill Layer, and Solid Color there makes the fill layer above the clicked row
// (#848). The menu's top level keeps its rows: ui_layer_context_menu_fits_short_screens.
void ui_layer_context_menu_new_offers_fill_layers() {
  VectorSettingsGuard settings_guard;
  patchy::ui::MainWindow window;
  window.resize(1100, 720);
  patchy::Document built(200, 120, patchy::PixelFormat::rgba8());
  built.add_layer(solid_layer(built, "Paper", QRect(0, 0, 200, 120), QColor(Qt::white)));
  built.add_layer(solid_layer(built, "Sun", QRect(40, 20, 50, 50), QColor(240, 180, 40)));
  built.add_layer(solid_layer(built, "Top", QRect(120, 30, 40, 40), QColor(40, 90, 200)));
  window.add_document_session(std::move(built), QStringLiteral("Fill Menu"));
  show_window(window);
  auto* layers = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  auto* layer_menu_fill = window.findChild<QMenu*>(QStringLiteral("layerNewFillMenu"));
  CHECK(layers != nullptr && layer_menu_fill != nullptr);
  if (layers == nullptr || layer_menu_fill == nullptr) {
    return;
  }
  const auto entry_texts = [](const QMenu& menu) {
    QStringList texts;
    for (auto* action : menu.actions()) {
      texts.push_back(action->isSeparator() ? QStringLiteral("-") : action->text().remove(QLatin1Char('&')));
    }
    return texts;
  };
  const auto layer_menu_entries = entry_texts(*layer_menu_fill);
  CHECK(layer_menu_entries == (QStringList{QStringLiteral("Solid Color..."), QStringLiteral("Gradient..."),
                                           QStringLiteral("Pattern...")}));

  QStringList new_entries;
  QStringList fill_entries;
  bool fill_submenu_shown = false;
  QTimer::singleShot(0, guarded([&] {
    QMenu* row_menu = nullptr;
    for (auto* widget : QApplication::topLevelWidgets()) {
      auto* menu = qobject_cast<QMenu*>(widget);
      if (menu != nullptr && menu->isVisible() && menu->objectName() == QStringLiteral("layerContextMenu")) {
        row_menu = menu;
        break;
      }
    }
    CHECK(row_menu != nullptr);
    if (row_menu == nullptr) {
      return;
    }
    QAction* new_entry = nullptr;
    for (auto* action : row_menu->actions()) {
      if (action->menu() != nullptr && action->menu()->objectName() == QStringLiteral("layerContextNewMenu")) {
        new_entry = action;
      }
    }
    CHECK(new_entry != nullptr);
    if (new_entry == nullptr) {
      row_menu->close();
      return;
    }
    auto* new_menu = new_entry->menu();
    QAction* fill_entry = nullptr;
    for (auto* action : new_menu->actions()) {
      new_entries.push_back(action->isSeparator() ? QStringLiteral("-") : action->text().remove(QLatin1Char('&')));
      if (action->menu() != nullptr && action->menu()->objectName() == QStringLiteral("layerContextNewFillMenu")) {
        fill_entry = action;
      }
    }
    CHECK(fill_entry != nullptr);
    if (fill_entry == nullptr) {
      row_menu->close();
      return;
    }
    auto* fill_menu = fill_entry->menu();
    fill_entries = entry_texts(*fill_menu);
    // Open New, then New Fill Layer, the way the keyboard does, and save the three popups.
    row_menu->setActiveAction(new_entry);
    QTest::keyClick(row_menu, Qt::Key_Right);
    QApplication::processEvents();
    new_menu->setActiveAction(fill_entry);
    QTest::keyClick(new_menu, Qt::Key_Right);
    QApplication::processEvents();
    fill_submenu_shown = new_menu->isVisible() && fill_menu->isVisible();
    if (fill_submenu_shown) {
      const auto origin = window.mapToGlobal(QPoint(0, 0));
      const std::vector<QWidget*> popups{row_menu, new_menu, fill_menu};
      QRect crop;
      for (auto* popup : popups) {
        crop = crop.united(QRect(popup->mapToGlobal(QPoint(0, 0)) - origin, popup->size()));
      }
      crop = crop.adjusted(-12, -12, 12, 12);
      QImage shot(crop.size(), QImage::Format_ARGB32_Premultiplied);
      shot.fill(window.palette().color(QPalette::Window));
      {
        QPainter painter(&shot);
        painter.drawPixmap(-crop.topLeft(), window.grab());
        for (auto* popup : popups) {
          painter.drawPixmap(popup->mapToGlobal(QPoint(0, 0)) - origin - crop.topLeft(), popup->grab());
        }
      }
      save_image_artifact("issue848_row_menu_new_fill_layer", shot);
    }
    // Solid Color... from the open submenu, as a click would; its color window takes the
    // foreground color.
    QTimer::singleShot(0, guarded([] {
      auto* dialog = find_top_level_dialog(QStringLiteral("patchyColorDialog"));
      CHECK(dialog != nullptr);
      if (dialog != nullptr) {
        dialog->accept();
      }
    }));
    fill_menu->setActiveAction(fill_menu->actions().value(0));
    QTest::keyClick(fill_menu, Qt::Key_Return);
    QApplication::processEvents();
    if (row_menu->isVisible()) {
      row_menu->close();
    }
  }));
  auto* row = layers->itemWidget(require_layer_item(*layers, QStringLiteral("Sun")));
  auto* name = row != nullptr ? row->findChild<QWidget*>(QStringLiteral("layerRowName")) : nullptr;
  CHECK(name != nullptr);
  if (name == nullptr) {
    return;
  }
  const auto local = name->rect().center();
  QContextMenuEvent event(QContextMenuEvent::Mouse, local, name->mapToGlobal(local));
  QApplication::sendEvent(name, &event);
  QApplication::processEvents();

  CHECK(fill_submenu_shown);
  const auto fill_row = new_entries.indexOf(QStringLiteral("New Fill Layer"));
  CHECK(fill_row >= 0 && new_entries.value(fill_row + 1) == QStringLiteral("New Adjustment Layer"));
  CHECK(new_entries.mid(0, 2) == (QStringList{QStringLiteral("New Layer"), QStringLiteral("New Folder")}));
  CHECK(fill_entries == layer_menu_entries);

  const auto& doc = std::as_const(patchy::ui::MainWindowTestAccess::document(window));
  const auto& stack = doc.layers();
  CHECK(stack.size() == 4U);
  if (stack.size() != 4U) {
    return;
  }
  CHECK(stack[1].name() == "Sun");
  CHECK(patchy::layer_is_fill_layer(stack[2]));
  CHECK(stack[3].name() == "Top");
  CHECK(doc.active_layer_id() == stack[2].id());
}

}  // namespace

std::vector<patchy::test::TestCase> layer_export_tests() {
  return {
      {"ui_layer_context_menu_fits_short_screens", ui_layer_context_menu_fits_short_screens},
      {"ui_layer_context_menu_new_offers_fill_layers", ui_layer_context_menu_new_offers_fill_layers},
      {"ui_layer_thumbnail_menu_offers_layer_export", ui_layer_thumbnail_menu_offers_layer_export},
      {"ui_copy_css_copies_selected_layers_as_classes", ui_copy_css_copies_selected_layers_as_classes},
      {"ui_copy_css_describes_shape_text_and_pixel_layers", ui_copy_css_describes_shape_text_and_pixel_layers},
      {"ui_layer_quick_export_png_writes_trimmed_named_files", ui_layer_quick_export_png_writes_trimmed_named_files},
      {"ui_layer_export_as_uses_chosen_format_and_options", ui_layer_export_as_uses_chosen_format_and_options},
      {"ui_layer_mask_thumbnail_export_writes_the_mask", ui_layer_mask_thumbnail_export_writes_the_mask},
      {"ui_layer_mask_thumbnails_frame_the_mask", ui_layer_mask_thumbnails_frame_the_mask},
      {"ui_layer_mask_thumbnail_shows_the_area_around_a_selection_mask",
       ui_layer_mask_thumbnail_shows_the_area_around_a_selection_mask},
  };
}
