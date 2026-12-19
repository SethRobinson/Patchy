// Patchy's built-in Color Lookup looks in the Color Lookup dialog and the scripting API
// (docs/builtin-luts.md).

#include "core/adjustment_layer.hpp"
#include "core/builtin_color_lookups.hpp"
#include "core/document.hpp"
#include "psd/psd_document_io.hpp"
#include "test_harness.hpp"
#include "ui/main_window.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"
#include "scripting_test_support.hpp"

#include <QAbstractItemView>
#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QLabel>
#include <QPainter>
#include <QPixmap>
#include <QTimer>

#include <cstdint>
#include <string>
#include <vector>

namespace {

using namespace patchy::test::ui;
using namespace patchy::test::ui::scripting_support;

const patchy::Layer* active_layer(patchy::ui::MainWindow& window) {
  const auto& document = std::as_const(patchy::ui::MainWindowTestAccess::document(window));
  if (!document.active_layer_id().has_value()) {
    return nullptr;
  }
  return document.find_layer(*document.active_layer_id());
}

// The dialog with its built-in list open, as one picture: the popup is its own window, so
// it is painted over the dialog at its offset.
void save_dialog_with_popup(QDialog& dialog, QComboBox& combo) {
  combo.showPopup();
  process_events_for(200);
  auto* popup = combo.view()->window();
  const QPixmap dialog_shot = dialog.grab();
  const QPixmap popup_shot = popup->grab();
  const QPoint offset = popup->mapToGlobal(QPoint(0, 0)) - dialog.mapToGlobal(QPoint(0, 0));
  const QRect bounds = QRect(QPoint(0, 0), dialog_shot.size()).united(QRect(offset, popup_shot.size()));
  QImage canvas(bounds.size(), QImage::Format_ARGB32_Premultiplied);
  canvas.fill(Qt::transparent);
  {
    QPainter painter(&canvas);
    painter.drawPixmap(-bounds.topLeft(), dialog_shot);
    painter.drawPixmap(offset - bounds.topLeft(), popup_shot);
  }
  save_image_artifact("ui_color_lookup_builtin_list", canvas);
  combo.hidePopup();
  process_events_for(50);
}

// Layer > New Adjustment Layer > Color Lookup: picking a built-in look embeds its table as
// Load LUT embeds a file (the same bytes as the shipped .cube, LUT3DFileName its file name),
// previews, survives a PSD save and open, and an edit of the layer, after Undo and Redo,
// shows the look selected under its display name.
void ui_color_lookup_dialog_embeds_a_builtin_look() {
  const auto* look = patchy::find_builtin_color_lookup("patchy-warm-fade");
  CHECK(look != nullptr);
  if (look == nullptr) {
    return;
  }
  const auto file_name = QString::fromStdString(patchy::builtin_color_lookup_file_name(*look));
  patchy::Document source(48, 32, patchy::PixelFormat::rgba8());
  source.add_pixel_layer("Paint", solid_pixels(48, 32, patchy::PixelFormat::rgba8(), QColor(200, 120, 60)));
  patchy::ui::MainWindow window;
  window.add_document_session(std::move(source), QStringLiteral("Builtin Look"));
  show_window(window);

  bool dialog_checked = false;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = qobject_cast<QDialog*>(find_top_level_dialog(QStringLiteral("patchyColorLookupDialog")));
    CHECK(dialog != nullptr);
    if (dialog == nullptr) {
      return;
    }
    auto* combo = dialog->findChild<QComboBox*>(QStringLiteral("colorLookupBuiltinCombo"));
    auto* name = dialog->findChild<QLabel*>(QStringLiteral("colorLookupNameLabel"));
    CHECK(combo != nullptr && name != nullptr);
    if (combo == nullptr || name == nullptr) {
      dialog->reject();
      return;
    }
    CHECK(combo->currentIndex() == -1);
    CHECK(combo->count() == static_cast<int>(patchy::builtin_color_lookups().size()));
    CHECK(combo->itemText(2) == QStringLiteral("Warm Fade"));
    const int index = combo->findData(QStringLiteral("patchy-warm-fade"));
    CHECK(index == 2);
    combo->setCurrentIndex(index);
    emit combo->activated(index);
    process_events_for(100);
    CHECK(name->text() == QStringLiteral("Warm Fade"));
    CHECK(name->toolTip() == file_name);
    save_widget_artifact("ui_color_lookup_builtin_picked", *dialog);
    save_dialog_with_popup(*dialog, *combo);
    dialog_checked = true;
    dialog->accept();
  }));
  require_action(window, "layerNewColorLookupAdjustmentAction")->trigger();
  QApplication::processEvents();
  CHECK(dialog_checked);

  const auto* layer = active_layer(window);
  CHECK(layer != nullptr);
  if (layer == nullptr) {
    return;
  }
  const auto settings = patchy::adjustment_settings_from_layer(*layer);
  CHECK(settings.has_value() && settings->kind == patchy::AdjustmentKind::ColorLookup);
  if (!settings.has_value() || settings->color_lookup.table == nullptr) {
    CHECK(false);
    return;
  }
  CHECK(QString::fromStdString(settings->color_lookup.name) == file_name);
  // The embedded bytes are the shipped file's.
  const auto folder = patchy::ui::MainWindow::bundled_luts_directory();
  CHECK(!folder.isEmpty());
  QFile shipped(QDir(folder).filePath(file_name));
  CHECK(shipped.open(QIODevice::ReadOnly));
  const auto shipped_bytes = shipped.readAll();
  CHECK(settings->color_lookup.table->source ==
        std::vector<std::uint8_t>(shipped_bytes.begin(), shipped_bytes.end()));
  CHECK(settings->color_lookup.table->source_format == "cube");
  const auto table_id = settings->color_lookup.table->id;

  // PSD save and open keep the name and the table.
  {
    const auto& document = std::as_const(patchy::ui::MainWindowTestAccess::document(window));
    const auto reread = patchy::psd::DocumentIo::read(patchy::psd::DocumentIo::write_layered_rgb8(document));
    bool found = false;
    for (const auto& reread_layer : reread.layers()) {
      const auto reread_settings = patchy::adjustment_settings_from_layer(reread_layer);
      if (reread_settings.has_value() && reread_settings->kind == patchy::AdjustmentKind::ColorLookup) {
        found = true;
        CHECK(QString::fromStdString(reread_settings->color_lookup.name) == file_name);
        CHECK(reread_settings->color_lookup.table != nullptr &&
              reread_settings->color_lookup.table->id == table_id);
      }
    }
    CHECK(found);
  }

  // Undo removes the layer, Redo brings it back, and editing it shows the look.
  require_hotkey_action(window, QStringLiteral("edit.undo"))->trigger();
  QApplication::processEvents();
  require_hotkey_action(window, QStringLiteral("edit.redo"))->trigger();
  QApplication::processEvents();
  bool edit_checked = false;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = qobject_cast<QDialog*>(find_top_level_dialog(QStringLiteral("patchyColorLookupDialog")));
    CHECK(dialog != nullptr);
    if (dialog == nullptr) {
      return;
    }
    auto* combo = dialog->findChild<QComboBox*>(QStringLiteral("colorLookupBuiltinCombo"));
    auto* name = dialog->findChild<QLabel*>(QStringLiteral("colorLookupNameLabel"));
    CHECK(combo != nullptr && name != nullptr);
    if (combo != nullptr && name != nullptr) {
      CHECK(combo->currentData().toString() == QStringLiteral("patchy-warm-fade"));
      CHECK(name->text() == QStringLiteral("Warm Fade"));
    }
    edit_checked = true;
    dialog->reject();
  }));
  require_action(window, "layerEditAdjustmentAction")->trigger();
  QApplication::processEvents();
  CHECK(edit_checked);
}

// app.listBuiltinLuts() lists every built-in look in the dialog's order with its permanent
// id, display name and the absolute path of its shipped .cube file.
void ui_script_list_builtin_luts() {
  patchy::ui::MainWindow window;
  show_window(window);
  CHECK(run_script(window, QStringLiteral(R"JS(
    var luts = app.listBuiltinLuts();
    console.log('count=' + luts.length);
    console.log('first=' + luts[0].id + '|' + luts[0].name);
    var fade = luts.filter(function (l) { return l.id === 'patchy-warm-fade'; })[0];
    console.log('fade=' + (fade ? fade.name + '|' + /\/patchy-warm-fade\.cube$/.test(fade.path) : 'missing'));
    var readable = luts.every(function (l) {
      var text = patchy.io.readTextFile(l.path);
      return text.indexOf('LUT_3D_SIZE 17') >= 0 && text.indexOf('TITLE "' + l.name + '"') >= 0;
    });
    console.log('readable=' + readable);
  )JS")));
  CHECK(backlog_contains(window, QStringLiteral("count=%1").arg(patchy::builtin_color_lookups().size())));
  CHECK(backlog_contains(window, QStringLiteral("first=patchy-warm|Warm")));
  CHECK(backlog_contains(window, QStringLiteral("fade=Warm Fade|true")));
  CHECK(backlog_contains(window, QStringLiteral("readable=true")));
}

}  // namespace

std::vector<patchy::test::TestCase> builtin_luts_ui_tests() {
  return {
      {"ui_color_lookup_dialog_embeds_a_builtin_look", ui_color_lookup_dialog_embeds_a_builtin_look},
      {"ui_script_list_builtin_luts", ui_script_list_builtin_luts},
  };
}
