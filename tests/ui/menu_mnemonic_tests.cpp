// Menu mnemonics (the underlined letters): two entries of one menu that share a letter make
// Qt step between them instead of running either, so the first press can land on the wrong
// command (GitHub issue 857: C in the Image menu highlighted Canvas Size, not Crop to
// Selection). These tests walk the menu bar in English and in every shipped translation.
#include <QAction>
#include <QApplication>
#include <QMap>
#include <QMenu>
#include <QMenuBar>
#include <QScopeGuard>
#include <QString>
#include <QStringList>
#include <QTest>
#include <QWidgetAction>
#include <QWindow>
#include <cstdio>
#include <optional>
#include <utility>
#include <vector>
#include "test_harness.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/localization.hpp"
#include "ui/main_window.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

namespace {

using namespace patchy::test::ui;
using Access = patchy::ui::MainWindowTestAccess;

// The letter Qt gives a menu text: the character after the first single '&' ("&&" is a
// literal ampersand), compared without case. QKeySequence::mnemonic reads the same rule but
// answers nothing on macOS, where menus have no mnemonics.
std::optional<QChar> menu_mnemonic(const QString& text) {
  for (qsizetype index = 0; index + 1 < text.size(); ++index) {
    if (text[index] != QLatin1Char('&')) {
      continue;
    }
    if (text[index + 1] != QLatin1Char('&')) {
      return text[index + 1].toUpper();
    }
    ++index;
  }
  return std::nullopt;
}

// Adds a line to `clashes` for every letter two visible entries of one menu share, and for a
// marker before a space, which underlines nothing ("Black & White" instead of "Black && White").
void check_entries(const QList<QAction*>& actions, const QString& path, QStringList& clashes) {
  QMap<QChar, QStringList> owners;
  for (const auto* action : actions) {
    // A widget row (the recent files list) draws no menu text. Disabled entries count: Qt
    // steps onto them too.
    if (!action->isVisible() || action->isSeparator() || qobject_cast<const QWidgetAction*>(action) != nullptr) {
      continue;
    }
    const auto letter = menu_mnemonic(action->text());
    if (!letter.has_value()) {
      continue;
    }
    if (letter->isSpace()) {
      clashes << QStringLiteral("%1: '%2' marks a space").arg(path, action->text());
      continue;
    }
    owners[*letter] << QStringLiteral("'%1'").arg(action->text());
  }
  for (auto owner = owners.cbegin(); owner != owners.cend(); ++owner) {
    if (owner.value().size() > 1) {
      clashes << QStringLiteral("%1: %2 is shared by %3")
                     .arg(path, QString(owner.key()), owner.value().join(QStringLiteral(" and ")));
    }
  }
}

void check_menu(QMenu& menu, const QString& path, QStringList& clashes, int& menus) {
  // Menus that fill or refresh when they open (Open Recent, Scripts, Window, the plug-in and
  // GEGL menus) are walked as the user sees them. Names that come from the user's files carry
  // no marker of their own: the menus double their ampersands.
  QMetaObject::invokeMethod(&menu, "aboutToShow");
  QApplication::processEvents();
  ++menus;
  check_entries(menu.actions(), path, clashes);
  for (auto* action : menu.actions()) {
    if (action->isVisible() && action->menu() != nullptr) {
      check_menu(*action->menu(), path + QStringLiteral(" > ") + action->text(), clashes, menus);
    }
  }
}

QStringList menu_bar_clashes(patchy::ui::MainWindow& window, const QString& label) {
  QStringList clashes;
  int menus = 0;
  check_entries(window.menuBar()->actions(), label + QStringLiteral("menu bar"), clashes);
  for (auto* action : window.menuBar()->actions()) {
    if (action->isVisible() && action->menu() != nullptr) {
      check_menu(*action->menu(), label + action->text(), clashes, menus);
    }
  }
  CHECK(menus >= 40);
  return clashes;
}

// Two layers, so the entries whose text follows the selection can show both texts.
std::pair<patchy::LayerId, patchy::LayerId> add_two_layer_document(patchy::ui::MainWindow& window) {
  patchy::Document document(64, 48, patchy::PixelFormat::rgba8());
  const auto lower =
      document.add_pixel_layer("Lower", solid_pixels(64, 48, patchy::PixelFormat::rgba8(), QColor(Qt::white))).id();
  const auto upper =
      document.add_pixel_layer("Upper", solid_pixels(64, 48, patchy::PixelFormat::rgba8(), QColor(Qt::blue))).id();
  document.set_active_layer(upper);
  window.add_document_session(std::move(document), QStringLiteral("Menu Mnemonics"));
  show_window(window);
  wait_for_legacy_plugin_scan(window);
  return {lower, upper};
}

// Link Layers reads Unlink Layers and Hide Layers reads Show Layers for this selection.
void link_and_hide(patchy::ui::MainWindow& window, const std::pair<patchy::LayerId, patchy::LayerId>& layers) {
  Access::select_layers(window, {layers.first, layers.second}, layers.second);
  QApplication::processEvents();
  const auto link_text = require_action(window, "layerLinkAction")->text();
  const auto hide_text = require_action(window, "layerToggleVisibilityAction")->text();
  require_action(window, "layerLinkAction")->trigger();
  require_action(window, "layerToggleVisibilityAction")->trigger();
  QApplication::processEvents();
  CHECK(require_action(window, "layerLinkAction")->text() != link_text);
  CHECK(require_action(window, "layerToggleVisibilityAction")->text() != hide_text);
}

void report(QStringList clashes) {
  clashes.removeDuplicates();
  for (const auto& clash : clashes) {
    std::printf("  %s\n", clash.toUtf8().constData());
  }
  CHECK(clashes.isEmpty());
}

void ui_menu_mnemonics_do_not_clash() {
  CHECK(menu_mnemonic(QStringLiteral("Cro&p to Selection")) == QLatin1Char('P'));
  CHECK(menu_mnemonic(QStringLiteral("Ro&tate && Flip")) == QLatin1Char('T'));
  CHECK(menu_mnemonic(QStringLiteral("Hide && &Lock")) == QLatin1Char('L'));
  CHECK(!menu_mnemonic(QStringLiteral("Bevel && Emboss...")).has_value());
  CHECK(!menu_mnemonic(QStringLiteral("Trailing &")).has_value());

  QStringList clashes;
  {
    patchy::ui::MainWindow window;
    show_window_empty(window);
    wait_for_legacy_plugin_scan(window);
    clashes += menu_bar_clashes(window, QString());
  }
  patchy::ui::MainWindow window;
  const auto layers = add_two_layer_document(window);
  clashes += menu_bar_clashes(window, QString());
  link_and_hide(window, layers);
  clashes += menu_bar_clashes(window, QString());
  // The Window menu numbers the open documents; the tenth must not answer to 1 too.
  for (int count = 1; count < 11; ++count) {
    window.add_document_session(patchy::Document(8, 8, patchy::PixelFormat::rgba8()), QStringLiteral("R&D"));
  }
  QApplication::processEvents();
  clashes += menu_bar_clashes(window, QString());
  const auto second = require_action(window, "windowDocument2Action")->text();
  const auto tenth = require_action(window, "windowDocument10Action")->text();
  CHECK(second.startsWith(QStringLiteral("&2 R&&D")));
  CHECK(tenth.startsWith(QStringLiteral("10 R&&D")));
  report(clashes);
}

// One press of P in the open Image menu runs Crop to Selection; the letter is a tool hotkey too
// (the Pen), and hotkeys used to take it first (GitHub issue 857). The key goes through the
// window, as the platform sends it, so the shortcuts get their chance at it.
void ui_image_menu_p_runs_crop_to_selection() {
#ifdef Q_OS_MACOS
  patchy::test::skip(patchy::test::SkipKind::platform, "macOS menus have no mnemonics");
#endif
  patchy::ui::MainWindow window;
  add_two_layer_document(window);
  auto* adjustments_menu = window.findChild<QMenu*>(QStringLiteral("imageAdjustmentsMenu"));
  CHECK(adjustments_menu != nullptr);
  auto* image_menu = qobject_cast<QMenu*>(adjustments_menu->parentWidget());
  CHECK(image_menu != nullptr);
  auto* canvas = require_canvas(window);
  require_action(window, "toolMarqueeAction")->trigger();
  drag(*canvas, canvas->widget_position_for_document_point(QPoint(8, 6)),
       canvas->widget_position_for_document_point(QPoint(28, 18)));
  QApplication::processEvents();
  const auto selected = canvas->selected_document_rect();
  CHECK(selected.has_value() && selected->width() < 64 && selected->height() < 48);
  const auto tool = canvas->tool();

  image_menu->popup(window.mapToGlobal(QPoint(60, 40)));
  QApplication::processEvents();
  CHECK(image_menu->isVisible() && image_menu->windowHandle() != nullptr);
  QTest::keyClick(image_menu->windowHandle(), Qt::Key_P);
  QApplication::processEvents();
  CHECK(canvas->tool() == tool);
  CHECK(!image_menu->isVisible());
  const auto& document = std::as_const(Access::document(window));
  CHECK(document.width() == selected->width() && document.height() == selected->height());

  // With the menu closed the same key is the tool's again.
  QTest::keyClick(window.windowHandle(), Qt::Key_P);
  QApplication::processEvents();
  CHECK(canvas->tool() != tool);
}

// The translations place their own markers, so each catalog is walked the same way.
void ui_translation_menu_mnemonics_do_not_clash() {
  auto& manager = patchy::ui::LocalizationManager::instance();
  const auto restore_language = qScopeGuard([&manager] { manager.set_language(QStringLiteral("en"), false); });
  patchy::ui::MainWindow window;
  const auto layers = add_two_layer_document(window);
  QStringList clashes;
  const auto walk_languages = [&] {
    for (const auto& language : manager.languages()) {
      CHECK(manager.set_language(language.code, false));
      QApplication::processEvents();
      clashes += menu_bar_clashes(window, language.code + QStringLiteral(": "));
    }
    CHECK(manager.set_language(QStringLiteral("en"), false));
    QApplication::processEvents();
  };
  walk_languages();
  link_and_hide(window, layers);
  walk_languages();
  report(clashes);
}

}  // namespace

std::vector<patchy::test::TestCase> menu_mnemonic_tests() {
  return {
      {"ui_menu_mnemonics_do_not_clash", ui_menu_mnemonics_do_not_clash},
      {"ui_image_menu_p_runs_crop_to_selection", ui_image_menu_p_runs_crop_to_selection},
      {"ui_translation_menu_mnemonics_do_not_clash", ui_translation_menu_mnemonics_do_not_clash},
  };
}
