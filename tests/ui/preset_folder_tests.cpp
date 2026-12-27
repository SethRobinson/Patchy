// Preset lists whose folders start closed (GitHub issue 888): the Style Manager and the Layer
// Style dialog's Style Presets page remember what the user opened, and the manager's search.
// Also the parts of that search the Brush Tip Manager shares.
#include "core/document.hpp"
#include "core/layer.hpp"
#include "psd/asl_io.hpp"
#include "ui/app_settings.hpp"
#include "ui/brush_tip_library.hpp"
#include "ui/brush_tip_manager_dialog.hpp"
#include "ui/layer_style_dialog.hpp"
#include "ui/preset_folder_state.hpp"
#include "ui/preset_grid_widget.hpp"
#include "ui/style_browser.hpp"
#include "ui/style_library.hpp"
#include "ui/style_manager_dialog.hpp"

#include "brush_pattern_palette_test_support.hpp"
#include "test_harness.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QDialog>
#include <QFile>
#include <QFileDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMap>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QString>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace {

using namespace patchy::test::ui;

struct MadeUpFolder {
  const char* name;
  patchy::RgbColor color;
};

// Made-up style files, as folders: 26 names times 4 kinds, cut to 103 (the reporter's count).
constexpr std::array<MadeUpFolder, 26> kMadeUpFolders{{
    {"Amber", {236, 160, 32}},   {"Arctic", {150, 210, 240}},  {"Autumn", {204, 92, 36}},
    {"Brushed", {150, 152, 158}}, {"Candy", {240, 110, 170}},   {"Copper", {190, 110, 70}},
    {"Crystal", {120, 220, 226}}, {"Desert", {216, 180, 120}},  {"Ember", {232, 76, 30}},
    {"Forest", {60, 130, 70}},    {"Frosted", {200, 220, 232}}, {"Garden", {120, 180, 70}},
    {"Glossy", {60, 120, 226}},   {"Harbor", {50, 90, 130}},    {"Ink", {36, 40, 60}},
    {"Jungle", {40, 150, 90}},    {"Lava", {220, 40, 20}},      {"Marble", {220, 216, 210}},
    {"Midnight", {40, 44, 110}},  {"Neon", {80, 250, 120}},     {"Ocean", {20, 130, 180}},
    {"Paper", {236, 228, 206}},   {"Plastic", {240, 70, 80}},   {"Retro", {230, 150, 90}},
    {"Stone", {130, 128, 122}},   {"Velvet", {120, 30, 90}},
}};
constexpr std::array<const char*, 4> kMadeUpKinds{"Buttons", "Edges", "Glows", "Titles"};

patchy::LayerStyle made_up_style(patchy::RgbColor color, int variant) {
  patchy::LayerStyle style;
  patchy::LayerColorOverlay overlay;
  overlay.enabled = true;
  overlay.color = color;
  style.color_overlays.push_back(overlay);
  if (variant % 2 == 0) {
    patchy::LayerDropShadow shadow;
    shadow.enabled = true;
    shadow.distance = 4.0F + static_cast<float>(variant);
    shadow.size = 4.0F;
    style.drop_shadows.push_back(shadow);
  }
  if (variant == 1 || variant == 2) {
    patchy::LayerStroke stroke;
    stroke.enabled = true;
    stroke.size = 2.0F + static_cast<float>(variant);
    stroke.color = variant == 1 ? patchy::RgbColor{250, 250, 250} : patchy::RgbColor{30, 30, 30};
    style.strokes.push_back(stroke);
  }
  if (variant >= 3) {
    patchy::LayerOuterGlow glow;
    glow.enabled = true;
    glow.color = color;
    glow.size = 14.0F;
    style.outer_glows.push_back(glow);
  }
  return style;
}

// `folders` folders of four styles each, named after the made-up files.
void fill_with_made_up_files(patchy::ui::StyleLibrary& library, int folders) {
  constexpr std::array<const char*, 4> kVariants{"Shadow", "Light Outline", "Dark Outline", "Glow"};
  int added = 0;
  for (const auto* kind : kMadeUpKinds) {
    for (const auto& base : kMadeUpFolders) {
      if (added == folders) {
        return;
      }
      ++added;
      const auto folder = QStringLiteral("%1 %2").arg(QString::fromLatin1(base.name), QString::fromLatin1(kind));
      for (int variant = 0; variant < static_cast<int>(kVariants.size()); ++variant) {
        const auto name = QStringLiteral("%1 %2").arg(
            QString::fromLatin1(base.name), QString::fromLatin1(kVariants[static_cast<std::size_t>(variant)]));
        CHECK(!library.add_style(name, made_up_style(base.color, variant), std::nullopt, {}, folder).isEmpty());
      }
    }
  }
}

using StyleTree = patchy::ui::StyleBrowserWidget;
using StyleGrid = patchy::ui::PresetGridWidget;

QStringList saved_open_folders() {
  auto folders = patchy::ui::app_settings().value(QString::fromLatin1(patchy::ui::kStyleOpenFoldersKey)).toStringList();
  folders.sort();
  return folders;
}

QTreeWidgetItem* folder_row(const QTreeWidget& tree, const QString& folder) {
  for (int index = 0; index < tree.topLevelItemCount(); ++index) {
    auto* item = tree.topLevelItem(index);
    if (item->data(0, patchy::ui::PresetTreeWidget::kFolderMarkerRole).toBool() &&
        item->data(0, Qt::UserRole).toString() == folder) {
      return item;
    }
  }
  return nullptr;
}

QTreeWidgetItem* entry_row(const QTreeWidget& tree, const QString& id) {
  for (int index = 0; index < tree.topLevelItemCount(); ++index) {
    auto* item = tree.topLevelItem(index);
    if (patchy::ui::PresetTreeWidget::item_entry_id(item) == id) {
      return item;
    }
    for (int child = 0; child < item->childCount(); ++child) {
      if (patchy::ui::PresetTreeWidget::item_entry_id(item->child(child)) == id) {
        return item->child(child);
      }
    }
  }
  return nullptr;
}

QStringList open_folders(const QTreeWidget& tree) {
  QStringList folders;
  for (int index = 0; index < tree.topLevelItemCount(); ++index) {
    const auto* item = tree.topLevelItem(index);
    if (item->data(0, patchy::ui::PresetTreeWidget::kFolderMarkerRole).toBool() && item->isExpanded()) {
      folders.append(item->data(0, Qt::UserRole).toString());
    }
  }
  folders.sort();
  return folders;
}

// The folders whose header is open; checks that the cells agree with their header.
QStringList open_folders(const StyleGrid& grid) {
  QStringList folders;
  for (int row = 0; row < grid.count(); ++row) {
    const auto* item = grid.item(row);
    if (StyleGrid::is_folder_item(item)) {
      if (StyleGrid::is_folder_expanded(item)) {
        folders.append(item->data(Qt::UserRole).toString());
      }
      continue;
    }
    const auto folder = item->data(StyleGrid::kFolderRole).toString();
    CHECK(folder.isEmpty() || item->isHidden() == !folders.contains(folder));
  }
  folders.sort();
  return folders;
}

// Every entry the tree shows now, by name.
QStringList shown_entries(const QTreeWidget& tree) {
  QStringList names;
  for (int index = 0; index < tree.topLevelItemCount(); ++index) {
    const auto* item = tree.topLevelItem(index);
    if (item->isHidden()) {
      continue;
    }
    if (!patchy::ui::PresetTreeWidget::item_entry_id(item).isEmpty()) {
      names.append(item->text(0));
    }
    for (int child = 0; item->isExpanded() && child < item->childCount(); ++child) {
      if (!item->child(child)->isHidden()) {
        names.append(item->child(child)->text(0));
      }
    }
  }
  names.sort();
  return names;
}

// Opens or closes a folder the way a user does: a double-click on its row.
void double_click_folder(QTreeWidget& tree, const QString& folder) {
  auto* row = folder_row(tree, folder);
  CHECK(row != nullptr);
  tree.scrollToItem(row);
  QApplication::processEvents();
  const auto center = tree.visualItemRect(row).center();
  send_mouse(*tree.viewport(), QEvent::MouseButtonPress, center, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*tree.viewport(), QEvent::MouseButtonRelease, center, Qt::LeftButton, Qt::NoButton);
  send_double_click(*tree.viewport(), center);
  QApplication::processEvents();
}

void click_folder(StyleGrid& grid, const QString& folder) {
  auto* header = grid.folder_item(folder);
  CHECK(header != nullptr);
  grid.scrollToItem(header);
  QApplication::processEvents();
  const auto center = grid.visualItemRect(header).center();
  send_mouse(*grid.viewport(), QEvent::MouseButtonPress, center, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*grid.viewport(), QEvent::MouseButtonRelease, center, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
}

// Right-clicks at `position` in the view, lets `look` see the menu and picks `action_name`.
void pick_from_context_menu(QAbstractItemView& view, QPoint position, const char* action_name,
                            const std::function<void(QMenu&)>& look = {}) {
  bool picked = false;
  QTimer::singleShot(0, guarded([&] {
    auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
    CHECK(menu != nullptr);
    if (look) {
      look(*menu);
    }
    auto* action = menu->findChild<QAction*>(QString::fromLatin1(action_name));
    CHECK(action != nullptr && action->isEnabled());
    picked = true;
    menu->close();
    action->trigger();
  }));
  QContextMenuEvent event(QContextMenuEvent::Mouse, position, view.viewport()->mapToGlobal(position));
  QApplication::sendEvent(view.viewport(), &event);
  QApplication::processEvents();
  CHECK(picked);
}

// A position below the last row, where nothing is.
QPoint empty_space(const QAbstractItemView& view) {
  const QPoint position(view.viewport()->width() / 2, view.viewport()->height() - 4);
  CHECK(!view.indexAt(position).isValid());
  return position;
}

void with_manager(patchy::ui::StyleLibrary& library, const std::function<void(QDialog&, StyleTree&)>& drive) {
  bool driven = false;
  when_dialog_visible(QStringLiteral("styleManagerDialog"), [&](QDialog& manager) {
    auto* tree = manager.findChild<StyleTree*>(QStringLiteral("styleManagerTree"));
    CHECK(tree != nullptr);
    QApplication::processEvents();
    drive(manager, *tree);
    driven = true;
    manager.reject();
  });
  (void)patchy::ui::request_style_manager(nullptr, library, {}, false);
  CHECK(driven);
}

struct StylesPage {
  QDialog& dialog;
  StyleTree& list;
  StyleGrid& grid;
  void show_grid(bool shown) const {
    auto* button = dialog.findChild<QToolButton*>(shown ? QStringLiteral("layerStyleStylesGridViewButton")
                                                        : QStringLiteral("layerStyleStylesListViewButton"));
    CHECK(button != nullptr);
    button->click();
    QApplication::processEvents();
    CHECK(grid.isVisible() == shown && list.isVisible() == !shown);
  }
};

// Opens the Layer Style dialog on its Style Presets page, in the grid.
void with_styles_page(patchy::ui::StyleLibrary& library, const std::function<void(const StylesPage&)>& drive) {
  SettingsValueRestorer grid_view(QStringLiteral("layerStyle/stylesGridView"));
  patchy::ui::set_stored_layer_style_styles_grid_view(true);
  patchy::Document document(96, 72, patchy::PixelFormat::rgba8());
  patchy::Layer layer(document.allocate_layer_id(), "Styled",
                      solid_pixels(48, 36, patchy::PixelFormat::rgba8(), QColor(80, 140, 220, 255)));
  bool driven = false;
  when_dialog_visible(QStringLiteral("patchyLayerStyleDialog"), [&](QDialog& dialog) {
    auto* categories = dialog.findChild<QListWidget*>(QStringLiteral("layerStyleCategoryList"));
    auto* list = dialog.findChild<StyleTree*>(QStringLiteral("layerStyleStylesBrowser"));
    // PresetGridWidget has no Q_OBJECT: found as the QListWidget it is.
    auto* grid = dynamic_cast<StyleGrid*>(dialog.findChild<QListWidget*>(QStringLiteral("layerStyleStylesGrid")));
    CHECK(categories != nullptr && list != nullptr && grid != nullptr);
    categories->setCurrentRow(0);
    QApplication::processEvents();
    CHECK(grid->isVisible());
    drive(StylesPage{dialog, *list, *grid});
    driven = true;
    dialog.reject();
  });
  (void)patchy::ui::request_layer_style_settings(nullptr, layer, {}, nullptr, nullptr, &library);
  CHECK(driven);
}

// Three folders of two styles each; returns the ids by "<Folder> <One|Two>".
QMap<QString, QString> add_abc_folders(patchy::ui::StyleLibrary& library) {
  QMap<QString, QString> ids;
  for (const char* folder : {"Alpha", "Beta", "Gamma"}) {
    for (const char* name : {"One", "Two"}) {
      const auto full = QStringLiteral("%1 %2").arg(QString::fromLatin1(folder), QString::fromLatin1(name));
      ids[full] = library.add_style(full, made_up_style({90, 140, 200}, 1), std::nullopt, {}, QString::fromLatin1(folder));
      CHECK(!ids[full].isEmpty());
    }
  }
  return ids;
}

void import_through_manager(QDialog& manager, const QString& path) {
  auto* import_button = manager.findChild<QPushButton*>(QStringLiteral("styleManagerImportButton"));
  CHECK(import_button != nullptr);
  when_dialog_visible(QStringLiteral("styleManagerImportFileDialog"), [path](QDialog& dialog) {
    auto* files = qobject_cast<QFileDialog*>(&dialog);
    CHECK(files != nullptr);
    files->selectFile(path);
    // selectFile leaves a focused name field alone, so the name is typed as well.
    if (auto* name_edit = files->findChild<QLineEdit*>(QStringLiteral("fileNameEdit")); name_edit != nullptr) {
      name_edit->setText(path);
    }
    QApplication::processEvents();
    dialog.accept();
  });
  import_button->click();
  QApplication::processEvents();
}

// One .asl file per folder name, holding `count` styles called "<folder> 1", "<folder> 2", ...
QString write_asl(const QTemporaryDir& directory, const QString& folder, int count) {
  patchy::ui::StyleLibrary source(directory.filePath(QStringLiteral("source ") + folder));
  QStringList ids;
  for (int index = 0; index < count; ++index) {
    ids.append(source.add_style(QStringLiteral("%1 %2").arg(folder).arg(index + 1), made_up_style({200, 90, 40}, index),
                                std::nullopt, {}, folder));
  }
  const auto path = directory.filePath(folder + QStringLiteral(".asl"));
  QString error;
  CHECK(source.export_asl(ids, path, error));
  return path;
}

QStringList names_in_asl(const QString& path) {
  QFile file(path);
  CHECK(file.open(QIODevice::ReadOnly));
  const auto bytes = file.readAll();
  std::string error;
  const auto parsed = patchy::psd::read_asl(
      std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(bytes.constData()),
                                    static_cast<std::size_t>(bytes.size())),
      error);
  CHECK(parsed.has_value());
  QStringList names;
  for (const auto& style : parsed->styles) {
    names.append(QString::fromStdString(style.name));
  }
  names.sort();
  return names;
}

// Presses Delete's button and answers its question; returns the question.
QString delete_with_yes(QDialog& manager, const char* button_name) {
  QString question;
  QTimer::singleShot(0, guarded([&question] {
    auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
    CHECK(box != nullptr);
    question = box->text();
    box->button(QMessageBox::Yes)->click();
  }));
  auto* button = manager.findChild<QPushButton*>(QString::fromLatin1(button_name));
  CHECK(button != nullptr && button->isEnabled());
  button->click();
  QApplication::processEvents();
  return question;
}

void edit_and_commit(QLineEdit& edit, const QString& text) {
  edit.setText(text);
  QMetaObject::invokeMethod(&edit, "editingFinished");
  QApplication::processEvents();
}

void ui_style_manager_many_style_files() {
  // The reporter's case: 103 imported style files. Also the pictures of the closed folders,
  // the context menu, the search and the Style Presets page.
  QTemporaryDir directory;
  CHECK(directory.isValid());
  patchy::ui::StyleLibrary library(directory.filePath(QStringLiteral("library")));
  fill_with_made_up_files(library, 103);
  CHECK(library.folders().size() == 103);
  with_manager(library, [](QDialog& manager, StyleTree& tree) {
    CHECK(tree.topLevelItemCount() == 103);
    CHECK(open_folders(tree).isEmpty());
    save_widget_artifact("ui_style_manager_many_style_files", manager);
    double_click_folder(tree, QStringLiteral("Autumn Buttons"));
    pick_from_context_menu(tree, tree.visualItemRect(folder_row(tree, QStringLiteral("Autumn Buttons"))).center(),
                           "styleBrowserCollapseAllAction", [&](QMenu& menu) {
                             save_window_popup_artifact("ui_style_manager_context_menu", manager, tree, menu);
                           });
    CHECK(open_folders(tree).isEmpty());
    auto* filter = manager.findChild<QLineEdit*>(QStringLiteral("styleManagerFilterEdit"));
    CHECK(filter != nullptr);
    filter->setText(QStringLiteral("neon"));
    QApplication::processEvents();
    CHECK(shown_entries(tree).size() == 16);  // four files of four styles
    // Enter goes to the first match (and not to the dialog's default button, Import).
    send_key(*filter, Qt::Key_Return);
    CHECK(tree.current_storage_id() == tree.first_visible_entry_id());
    CHECK(tree.selected_storage_ids().size() == 1);
    save_widget_artifact("ui_style_manager_search", manager);
  });
  CHECK(saved_open_folders().isEmpty());
  with_styles_page(library, [](const StylesPage& page) {
    CHECK(open_folders(page.grid).isEmpty());
    save_widget_artifact("ui_style_presets_page_folders_closed", page.dialog);
    // Near the top, so the pictures show it open.
    click_folder(page.grid, QStringLiteral("Autumn Buttons"));
    CHECK(open_folders(page.grid) == QStringList{QStringLiteral("Autumn Buttons")});
    save_widget_artifact("ui_style_presets_page_folders_opened", page.dialog);
    page.show_grid(false);
    save_widget_artifact("ui_style_presets_page_folders_list", page.dialog);
  });
}

void ui_style_folders_start_closed_and_are_remembered() {
  QTemporaryDir directory;
  CHECK(directory.isValid());
  const auto storage = directory.filePath(QStringLiteral("library"));
  {
    patchy::ui::StyleLibrary library(storage);
    (void)add_abc_folders(library);
    with_manager(library, [](QDialog&, StyleTree& tree) {
      CHECK(open_folders(tree).isEmpty());
      double_click_folder(tree, QStringLiteral("Beta"));
      CHECK(open_folders(tree) == QStringList{QStringLiteral("Beta")});
      CHECK(saved_open_folders() == QStringList{QStringLiteral("Beta")});
    });
  }
  // The next launch: a new library over the same files.
  patchy::ui::StyleLibrary library(storage);
  const auto beta = QStringList{QStringLiteral("Beta")};
  with_manager(library, [&](QDialog&, StyleTree& tree) {
    CHECK(open_folders(tree) == beta);
    // A folder that arrives without an import here (another window's) starts closed.
    CHECK(!library.add_style(QStringLiteral("Delta One"), made_up_style({10, 20, 30}, 0), std::nullopt, {},
                             QStringLiteral("Delta")).isEmpty());
    CHECK(folder_row(tree, QStringLiteral("Delta")) != nullptr);
    CHECK(open_folders(tree) == beta);
  });
  with_styles_page(library, [&](const StylesPage& page) {
    CHECK(open_folders(page.grid) == beta);
    CHECK(open_folders(page.list) == beta);
    // The grid and the list keep the same folders open.
    click_folder(page.grid, QStringLiteral("Alpha"));
    const QStringList alpha_beta{QStringLiteral("Alpha"), QStringLiteral("Beta")};
    CHECK(open_folders(page.grid) == alpha_beta);
    page.show_grid(false);
    CHECK(open_folders(page.list) == alpha_beta);
    CHECK(saved_open_folders() == alpha_beta);
    double_click_folder(page.list, QStringLiteral("Gamma"));
    page.show_grid(true);
    CHECK(open_folders(page.grid).contains(QStringLiteral("Gamma")));

    // The manager over the page starts from the same folders, and the page follows it.
    auto* manage = page.dialog.findChild<QPushButton*>(QStringLiteral("layerStyleManageStylesButton"));
    CHECK(manage != nullptr);
    bool managed = false;
    when_dialog_visible(QStringLiteral("styleManagerDialog"), [&](QDialog& manager) {
      auto* tree = manager.findChild<StyleTree*>(QStringLiteral("styleManagerTree"));
      CHECK(tree != nullptr);
      CHECK(open_folders(*tree) ==
            (QStringList{QStringLiteral("Alpha"), QStringLiteral("Beta"), QStringLiteral("Gamma")}));
      double_click_folder(*tree, QStringLiteral("Beta"));
      managed = true;
      manager.reject();
    });
    manage->click();
    CHECK(managed);
    const QStringList alpha_gamma{QStringLiteral("Alpha"), QStringLiteral("Gamma")};
    CHECK(open_folders(page.grid) == alpha_gamma);
    CHECK(open_folders(page.list) == alpha_gamma);
    click_folder(page.grid, QStringLiteral("Alpha"));
    click_folder(page.grid, QStringLiteral("Gamma"));
    CHECK(open_folders(page.grid).isEmpty() && open_folders(page.list).isEmpty());
  });
  // Nothing open leaves nothing behind.
  CHECK(!patchy::ui::app_settings().contains(QString::fromLatin1(patchy::ui::kStyleOpenFoldersKey)));
}

void ui_style_list_shows_without_opening_the_current_styles_folder() {
  // Qt scrolls to the current row when a view shows and opens its parents on the way. The list
  // sits hidden behind the grid with a current style, and that must not reopen its folder or
  // pass for the user's choice.
  QTemporaryDir directory;
  CHECK(directory.isValid());
  patchy::ui::StyleLibrary library(directory.filePath(QStringLiteral("library")));
  const auto ids = add_abc_folders(library);
  with_styles_page(library, [&](const StylesPage& page) {
    page.list.reload(ids[QStringLiteral("Beta Two")]);
    page.grid.reload(ids[QStringLiteral("Beta Two")]);
    const auto beta = QStringList{QStringLiteral("Beta")};
    CHECK(open_folders(page.list) == beta && open_folders(page.grid) == beta);
    CHECK(saved_open_folders().isEmpty());  // Patchy opened it, not the user
    click_folder(page.grid, QStringLiteral("Beta"));
    CHECK(open_folders(page.list).isEmpty());
    page.show_grid(false);
    CHECK(page.list.current_storage_id() == ids[QStringLiteral("Beta Two")]);
    CHECK(open_folders(page.list).isEmpty());
    CHECK(library.rename_style(ids[QStringLiteral("Alpha One")], QStringLiteral("Alpha First")));
    QApplication::processEvents();
    CHECK(page.list.current_storage_id() == ids[QStringLiteral("Beta Two")]);
    CHECK(open_folders(page.list).isEmpty());
    CHECK(saved_open_folders().isEmpty());
  });
}

void ui_style_manager_import_opens_only_the_new_folder() {
  QTemporaryDir directory;
  CHECK(directory.isValid());
  const auto first_path = write_asl(directory, QStringLiteral("Paint Marks"), 3);
  const auto second_path = write_asl(directory, QStringLiteral("Soft Plastics"), 2);
  patchy::ui::StyleLibrary library(directory.filePath(QStringLiteral("library")));
  (void)add_abc_folders(library);
  with_manager(library, [&](QDialog& manager, StyleTree& tree) {
    double_click_folder(tree, QStringLiteral("Alpha"));
    import_through_manager(manager, first_path);
    CHECK(open_folders(tree) == (QStringList{QStringLiteral("Alpha"), QStringLiteral("Paint Marks")}));
    const auto* first = library.find_entry(tree.current_storage_id());
    CHECK(first != nullptr && first->name == QStringLiteral("Paint Marks 1"));
    CHECK(tree.viewport()->rect().intersects(tree.visualItemRect(tree.currentItem())));
    // The next import closes the folder the one before opened, so a run of them stays short.
    import_through_manager(manager, second_path);
    CHECK(open_folders(tree) == (QStringList{QStringLiteral("Alpha"), QStringLiteral("Soft Plastics")}));
    CHECK(library.find_entry(tree.current_storage_id())->name == QStringLiteral("Soft Plastics 1"));
    CHECK(saved_open_folders() == QStringList{QStringLiteral("Alpha")});
    // An import during a search ends it: the new styles would not show otherwise.
    auto* filter = manager.findChild<QLineEdit*>(QStringLiteral("styleManagerFilterEdit"));
    filter->setText(QStringLiteral("gamma"));
    import_through_manager(manager, first_path);
    CHECK(filter->text().isEmpty());
    CHECK(library.find_entry(tree.current_storage_id())->name == QStringLiteral("Paint Marks 1"));
    CHECK(open_folders(tree) == (QStringList{QStringLiteral("Alpha"), QStringLiteral("Paint Marks")}));
  });
  CHECK(library.entries().size() == 11U);
  with_manager(library, [](QDialog&, StyleTree& tree) {
    CHECK(open_folders(tree) == QStringList{QStringLiteral("Alpha")});
  });

  // From the Style Presets page the imported file is open there too, and so is New Style's.
  with_styles_page(library, [&](const StylesPage& page) {
    auto* manage = page.dialog.findChild<QPushButton*>(QStringLiteral("layerStyleManageStylesButton"));
    when_dialog_visible(QStringLiteral("styleManagerDialog"), [&](QDialog& manager) {
      import_through_manager(manager, second_path);
      manager.reject();
    });
    manage->click();
    CHECK(open_folders(page.grid) == (QStringList{QStringLiteral("Alpha"), QStringLiteral("Soft Plastics")}));
    when_dialog_visible(QStringLiteral("layerStyleNewStyleDialog"), [](QDialog& prompt) {
      prompt.findChild<QLineEdit*>(QStringLiteral("layerStyleNewStyleNameEdit"))->setText(QStringLiteral("Mine"));
      prompt.findChild<QComboBox*>(QStringLiteral("layerStyleNewStyleFolderCombo"))
          ->setCurrentText(QStringLiteral("My Styles"));
      prompt.accept();
    });
    page.dialog.findChild<QPushButton*>(QStringLiteral("layerStyleNewStyleButton"))->click();
    CHECK(open_folders(page.grid) == (QStringList{QStringLiteral("Alpha"), QStringLiteral("My Styles")}));
    const auto* saved = library.find_entry(page.grid.current_id());
    CHECK(saved != nullptr && saved->name == QStringLiteral("Mine"));
  });
  CHECK(saved_open_folders() == QStringList{QStringLiteral("Alpha")});
}

void ui_style_folders_collapse_all_and_expand_all() {
  QTemporaryDir directory;
  CHECK(directory.isValid());
  patchy::ui::StyleLibrary library(directory.filePath(QStringLiteral("library")));
  (void)add_abc_folders(library);
  const QStringList all{QStringLiteral("Alpha"), QStringLiteral("Beta"), QStringLiteral("Gamma")};
  const auto has_export = [](QMenu& menu) {
    return menu.findChild<QAction*>(QStringLiteral("styleBrowserExportAction")) != nullptr;
  };
  with_manager(library, [&](QDialog&, StyleTree& tree) {
    // Empty space has no style to export and still offers both.
    pick_from_context_menu(tree, empty_space(tree), "styleBrowserExpandAllAction",
                           [&](QMenu& menu) { CHECK(!has_export(menu)); });
    CHECK(open_folders(tree) == all);
    CHECK(saved_open_folders() == all);
    pick_from_context_menu(tree, tree.visualItemRect(folder_row(tree, QStringLiteral("Alpha"))).center(),
                           "styleBrowserCollapseAllAction", [&](QMenu& menu) { CHECK(has_export(menu)); });
    CHECK(open_folders(tree).isEmpty());
    CHECK(saved_open_folders().isEmpty());
  });
  with_styles_page(library, [&](const StylesPage& page) {
    pick_from_context_menu(page.grid, empty_space(page.grid), "styleBrowserExpandAllAction",
                           [&](QMenu& menu) { CHECK(!has_export(menu)); });
    CHECK(open_folders(page.grid) == all);
    pick_from_context_menu(page.grid, page.grid.visualItemRect(page.grid.folder_item(QStringLiteral("Alpha"))).center(),
                           "styleBrowserCollapseAllAction", [&](QMenu& menu) { CHECK(has_export(menu)); });
    CHECK(open_folders(page.grid).isEmpty());
    // The No Style row and cell.
    pick_from_context_menu(page.grid, page.grid.visualItemRect(page.grid.item(0)).center(),
                           "styleBrowserExpandAllAction", [&](QMenu& menu) { CHECK(!has_export(menu)); });
    page.show_grid(false);
    CHECK(open_folders(page.list) == all);
    pick_from_context_menu(page.list, page.list.visualItemRect(page.list.topLevelItem(0)).center(),
                           "styleBrowserCollapseAllAction", [&](QMenu& menu) { CHECK(!has_export(menu)); });
    CHECK(open_folders(page.list).isEmpty());
    CHECK(saved_open_folders().isEmpty());
  });
}

void ui_style_manager_search_keeps_folders_and_hidden_styles() {
  QTemporaryDir directory;
  CHECK(directory.isValid());
  patchy::ui::StyleLibrary library(directory.filePath(QStringLiteral("library")));
  const auto ids = add_abc_folders(library);
  with_manager(library, [&](QDialog& manager, StyleTree& tree) {
    auto* filter = manager.findChild<QLineEdit*>(QStringLiteral("styleManagerFilterEdit"));
    auto* name_edit = manager.findChild<QLineEdit*>(QStringLiteral("styleManagerNameEdit"));
    auto* folder_edit = manager.findChild<QLineEdit*>(QStringLiteral("styleManagerFolderEdit"));
    auto* delete_button = manager.findChild<QPushButton*>(QStringLiteral("styleManagerDeleteButton"));
    auto* duplicate_button = manager.findChild<QPushButton*>(QStringLiteral("styleManagerDuplicateButton"));
    CHECK(filter != nullptr && name_edit != nullptr && folder_edit != nullptr && delete_button != nullptr &&
          duplicate_button != nullptr);
    const auto beta = QStringList{QStringLiteral("Beta")};
    double_click_folder(tree, QStringLiteral("Beta"));
    tree.setCurrentItem(entry_row(tree, ids[QStringLiteral("Beta One")]));
    CHECK(name_edit->text() == QStringLiteral("Beta One"));

    // The search opens what it finds; the style it hides is no longer what the buttons act on.
    filter->setText(QStringLiteral(" TWO "));
    CHECK(shown_entries(tree) ==
          (QStringList{QStringLiteral("Alpha Two"), QStringLiteral("Beta Two"), QStringLiteral("Gamma Two")}));
    CHECK(tree.selected_storage_ids().isEmpty());
    CHECK(name_edit->text().isEmpty() && !name_edit->isEnabled() && !delete_button->isEnabled());
    // Opening and closing folders now changes nothing that is kept.
    double_click_folder(tree, QStringLiteral("Alpha"));
    CHECK(!folder_row(tree, QStringLiteral("Alpha"))->isExpanded());
    pick_from_context_menu(tree, empty_space(tree), "styleBrowserCollapseAllAction");
    CHECK(open_folders(tree).isEmpty());
    pick_from_context_menu(tree, empty_space(tree), "styleBrowserExpandAllAction");
    CHECK(saved_open_folders() == beta);
    filter->clear();
    CHECK(open_folders(tree) == beta);
    CHECK(shown_entries(tree) == (QStringList{QStringLiteral("Beta One"), QStringLiteral("Beta Two")}));
    CHECK(saved_open_folders() == beta);

    // A rename during a search: still filtered, and a style that no longer matches leaves the list.
    filter->setText(QStringLiteral("one"));
    tree.setCurrentItem(entry_row(tree, ids[QStringLiteral("Alpha One")]));
    edit_and_commit(*name_edit, QStringLiteral("Alpha One B"));
    CHECK(shown_entries(tree) ==
          (QStringList{QStringLiteral("Alpha One B"), QStringLiteral("Beta One"), QStringLiteral("Gamma One")}));
    CHECK(tree.selected_storage_ids() == QStringList{ids[QStringLiteral("Alpha One")]});
    edit_and_commit(*name_edit, QStringLiteral("Alpha First"));
    CHECK(shown_entries(tree) == (QStringList{QStringLiteral("Beta One"), QStringLiteral("Gamma One")}));
    CHECK(tree.selected_storage_ids().isEmpty() && !delete_button->isEnabled());
    filter->clear();
    CHECK(open_folders(tree) == beta);
    CHECK(saved_open_folders() == beta);

    // Export and Delete of a folder take only the styles the search shows.
    filter->setText(QStringLiteral("two"));
    tree.setCurrentItem(folder_row(tree, QStringLiteral("Gamma")));
    CHECK(tree.selected_storage_ids() == QStringList{ids[QStringLiteral("Gamma Two")]});
    const auto exported = directory.filePath(QStringLiteral("found.asl"));
    CHECK(tree.export_selection_to(exported));
    CHECK(names_in_asl(exported) == QStringList{QStringLiteral("Gamma Two")});
    CHECK(delete_with_yes(manager, "styleManagerDeleteButton").contains(QStringLiteral("Gamma Two")));
    CHECK(library.find_entry(ids[QStringLiteral("Gamma Two")]) == nullptr);
    CHECK(library.find_entry(ids[QStringLiteral("Gamma One")]) != nullptr);
    CHECK(shown_entries(tree) == (QStringList{QStringLiteral("Alpha Two"), QStringLiteral("Beta Two")}));

    // The Folder field moves only what shows, and the new folder starts closed after the search.
    tree.setCurrentItem(folder_row(tree, QStringLiteral("Beta")));
    edit_and_commit(*folder_edit, QStringLiteral("Moved"));
    CHECK(library.find_entry(ids[QStringLiteral("Beta Two")])->folder == QStringLiteral("Moved"));
    CHECK(library.find_entry(ids[QStringLiteral("Beta One")])->folder == QStringLiteral("Beta"));
    CHECK(shown_entries(tree) == (QStringList{QStringLiteral("Alpha Two"), QStringLiteral("Beta Two")}));
    CHECK(saved_open_folders() == beta);

    // A copy the search finds keeps the search; one it would hide ends it.
    tree.setCurrentItem(entry_row(tree, ids[QStringLiteral("Alpha Two")]));
    duplicate_button->click();
    QApplication::processEvents();
    CHECK(filter->text() == QStringLiteral("two"));
    const auto copy = tree.selected_storage_ids();
    CHECK(copy.size() == 1 && copy.front() != ids[QStringLiteral("Alpha Two")]);
    CHECK(shown_entries(tree).size() == 3);
    filter->clear();
    CHECK(open_folders(tree) == beta);
    CHECK(saved_open_folders() == beta);
  });
}

void ui_style_manager_renamed_folder_stays_open() {
  QTemporaryDir directory;
  CHECK(directory.isValid());
  patchy::ui::StyleLibrary library(directory.filePath(QStringLiteral("library")));
  const auto ids = add_abc_folders(library);
  with_manager(library, [&](QDialog& manager, StyleTree& tree) {
    auto* folder_edit = manager.findChild<QLineEdit*>(QStringLiteral("styleManagerFolderEdit"));
    double_click_folder(tree, QStringLiteral("Beta"));
    tree.setCurrentItem(folder_row(tree, QStringLiteral("Beta")));
    edit_and_commit(*folder_edit, QStringLiteral("Better"));
    CHECK(open_folders(tree) == QStringList{QStringLiteral("Better")});
    CHECK(tree.current_folder() == QStringLiteral("Better"));
    CHECK(saved_open_folders() == QStringList{QStringLiteral("Better")});
    // A closed one stays closed.
    tree.setCurrentItem(folder_row(tree, QStringLiteral("Alpha")));
    edit_and_commit(*folder_edit, QStringLiteral("Aleph"));
    CHECK(tree.current_folder() == QStringLiteral("Aleph"));
    CHECK(open_folders(tree) == QStringList{QStringLiteral("Better")});
    // One style moved to a closed folder shows there, without that being kept.
    tree.setCurrentItem(entry_row(tree, ids[QStringLiteral("Beta One")]));
    edit_and_commit(*folder_edit, QStringLiteral("Gamma"));
    CHECK(tree.current_storage_id() == ids[QStringLiteral("Beta One")]);
    CHECK(open_folders(tree) == (QStringList{QStringLiteral("Better"), QStringLiteral("Gamma")}));
    CHECK(saved_open_folders() == QStringList{QStringLiteral("Better")});
  });
}

void ui_brush_tip_manager_filter_survives_edits() {
  // The Brush Tip Manager's Filter runs on the same tree: an edit keeps the list filtered, and
  // Delete on a folder leaves the tips the filter hides.
  QTemporaryDir directory;
  CHECK(directory.isValid());
  patchy::ui::BrushTipLibrary library(directory.filePath(QStringLiteral("tips")));
  QMap<QString, QString> ids;
  for (const char* folder : {"Dry", "Wet"}) {
    for (const char* name : {"Chalk", "Ink"}) {
      const auto full = QStringLiteral("%1 %2").arg(QString::fromLatin1(folder), QString::fromLatin1(name));
      ids[full] = library.add_tip(full, make_bar_tip_image(), 0.25, QString::fromLatin1(folder));
      CHECK(!ids[full].isEmpty());
    }
  }
  bool driven = false;
  when_dialog_visible(QStringLiteral("brushTipManagerDialog"), [&](QDialog& manager) {
    auto* tree = dynamic_cast<patchy::ui::PresetTreeWidget*>(
        manager.findChild<QTreeWidget*>(QStringLiteral("brushTipManagerTree")));
    auto* filter = manager.findChild<QLineEdit*>(QStringLiteral("brushTipManagerFilterEdit"));
    auto* name_edit = manager.findChild<QLineEdit*>(QStringLiteral("brushTipNameEdit"));
    auto* delete_button = manager.findChild<QPushButton*>(QStringLiteral("brushTipManagerDeleteButton"));
    CHECK(tree != nullptr && filter != nullptr && name_edit != nullptr && delete_button != nullptr);
    // Its folders start open, as before.
    CHECK(open_folders(*tree) == (QStringList{QStringLiteral("Dry"), QStringLiteral("Wet")}));
    double_click_folder(*tree, QStringLiteral("Dry"));
    const auto wet = QStringList{QStringLiteral("Wet")};
    CHECK(open_folders(*tree) == wet);
    tree->setCurrentItem(entry_row(*tree, ids[QStringLiteral("Wet Chalk")]));
    filter->setText(QStringLiteral("ink"));
    CHECK(tree->selected_ids().isEmpty() && !delete_button->isEnabled());
    send_key(*filter, Qt::Key_Return);
    CHECK(tree->selected_ids() == QStringList{ids[QStringLiteral("Dry Ink")]});

    tree->setCurrentItem(entry_row(*tree, ids[QStringLiteral("Dry Ink")]));
    edit_and_commit(*name_edit, QStringLiteral("Dry Ink B"));
    CHECK(shown_entries(*tree) == (QStringList{QStringLiteral("Dry Ink B"), QStringLiteral("Wet Ink")}));
    CHECK(tree->selected_ids() == QStringList{ids[QStringLiteral("Dry Ink")]});

    tree->setCurrentItem(folder_row(*tree, QStringLiteral("Dry")));
    CHECK(delete_with_yes(manager, "brushTipManagerDeleteButton").contains(QStringLiteral("Dry Ink B")));
    CHECK(library.find_entry(ids[QStringLiteral("Dry Ink")]) == nullptr);
    CHECK(library.find_entry(ids[QStringLiteral("Dry Chalk")]) != nullptr);
    CHECK(shown_entries(*tree) == QStringList{QStringLiteral("Wet Ink")});
    filter->clear();
    CHECK(open_folders(*tree) == wet);  // the folder closed before the filter is closed again
    driven = true;
    manager.reject();
  });
  patchy::ui::request_brush_tip_manager(nullptr, library, {}, {}, {});
  CHECK(driven);
}

}  // namespace

std::vector<patchy::test::TestCase> preset_folder_tests() {
  return {
      {"ui_style_manager_many_style_files", ui_style_manager_many_style_files},
      {"ui_style_folders_start_closed_and_are_remembered", ui_style_folders_start_closed_and_are_remembered},
      {"ui_style_list_shows_without_opening_the_current_styles_folder",
       ui_style_list_shows_without_opening_the_current_styles_folder},
      {"ui_style_manager_import_opens_only_the_new_folder", ui_style_manager_import_opens_only_the_new_folder},
      {"ui_style_folders_collapse_all_and_expand_all", ui_style_folders_collapse_all_and_expand_all},
      {"ui_style_manager_search_keeps_folders_and_hidden_styles",
       ui_style_manager_search_keeps_folders_and_hidden_styles},
      {"ui_style_manager_renamed_folder_stays_open", ui_style_manager_renamed_folder_stays_open},
      {"ui_brush_tip_manager_filter_survives_edits", ui_brush_tip_manager_filter_survives_edits},
  };
}
