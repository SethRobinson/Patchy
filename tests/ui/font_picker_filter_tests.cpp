// The text bar font picker's Recent section (GitHub issue 569), its Favorites (GitHub issue 630),
// its Style and Language filters (GitHub issue 570), the hidden-matches hint (GitHub issue 647) and
// plain family names without Qt's foundry suffix (GitHub issue 646 follow-up), English names
// for families listed in another script (GitHub issue 691) and the extra sections a caller puts
// above Recent (GitHub issue 692), and Sort by Language (GitHub issue 865 follow-up). See
// docs/font-picker.md.
#include "ui/app_settings.hpp"
#include "ui/dialog_utils.hpp"
#include "ui/font_display_names.hpp"
#include "ui/font_face_name_index.hpp"
#include "ui/font_family_filters.hpp"
#include "ui/font_picker.hpp"
#include "ui/main_window.hpp"
#include "ui/text_font_service.hpp"
#include "ui/theme_palette.hpp"
#include "test_fonts.hpp"
#include "test_harness.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QCollator>
#include <QComboBox>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QHoverEvent>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QListView>
#include <QPainter>
#include <QRawFont>
#include <QScrollBar>
#include <QSet>
#include <QStandardPaths>
#include <QStringListModel>
#include <QScopeGuard>
#include <QSignalBlocker>
#include <QSplitter>
#include <QTest>
#include <QTimer>
#include <QToolButton>

#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <utility>
#include <vector>

using namespace patchy::test::ui;

namespace {

using patchy::ui::FontPickerRowButton;
using patchy::ui::FontPickerRowKind;

struct StandardPathsTestMode {
  StandardPathsTestMode() { QStandardPaths::setTestModeEnabled(true); }
  ~StandardPathsTestMode() { QStandardPaths::setTestModeEnabled(false); }
};

void reset_picker_settings() {
  auto settings = patchy::ui::app_settings();
  settings.remove(QString::fromLatin1(patchy::ui::kFontPickerRecentFamiliesKey));
  settings.remove(QString::fromLatin1(patchy::ui::kFontPickerStyleFilterKey));
  settings.remove(QString::fromLatin1(patchy::ui::kFontPickerLanguageFilterKey));
  settings.remove(QString::fromLatin1(patchy::ui::kFontPickerFavoriteFamiliesKey));
  settings.remove(QString::fromLatin1(patchy::ui::kFontPickerFavoritesOnlyKey));
  settings.remove(QString::fromLatin1(patchy::ui::kFontPickerRecentPaneHeightKey));
  settings.sync();
}

// The pane above the divider, which shows the top sections' rows (Recent and a caller's extra
// sections); the full list under it holds every row with those hidden.
QListView* pinned_list(const QWidget& popup) {
  return popup.findChild<QListView*>(QStringLiteral("textFontPickerRecentList"));
}

// The view that shows `row` of the popup's row model: the pinned pane for a row of the top
// sections, else the full list. Row numbers are the same in both views.
QListView& row_view(QListView& list, int row) {
  auto* pinned = pinned_list(*list.window());
  return pinned != nullptr && pinned->isVisible() && row < pinned->model()->rowCount() ? *pinned : list;
}

// Whether `view` shows the whole of `row` inside its viewport.
bool row_in_view(const QListView& view, int row) {
  const auto rect = view.visualRect(view.model()->index(row, 0));
  return view.isVisible() && rect.isValid() && view.viewport()->rect().contains(rect);
}

QWidget* open_picker_popup(patchy::ui::FontPickerCombo& picker) {
  picker.showPopup();
  QApplication::processEvents();
  for (auto* widget : QApplication::topLevelWidgets()) {
    if (widget->objectName() == QString::fromLatin1(patchy::ui::kFontPickerPopupObjectName) && widget->isVisible()) {
      return widget;
    }
  }
  return nullptr;
}

// The families the picker offers, each once: its combo keeps a row per foundry copy where Qt's
// Linux database lists a family several foundries install (GitHub issue 646 follow-up).
QStringList listed_families(const QComboBox& picker) {
  QStringList rows;
  for (int row = 0; row < picker.count(); ++row) {
    rows.append(picker.itemText(row));
  }
  return patchy::ui::font_families_without_foundries(rows);
}

FontPickerRowKind row_kind(const QModelIndex& index) {
  return static_cast<FontPickerRowKind>(index.data(patchy::ui::kFontPickerRowKindRole).toInt());
}

QStringList family_rows(const QListView& list, bool recent) {
  QStringList out;
  auto* model = list.model();
  for (int row = 0; row < model->rowCount(); ++row) {
    const auto index = model->index(row, 0);
    if (row_kind(index) == FontPickerRowKind::family &&
        index.data(patchy::ui::kFontPickerRecentRowRole).toBool() == recent) {
      out.append(index.data(Qt::DisplayRole).toString());
    }
  }
  return out;
}

int header_rows(const QListView& list) {
  int headers = 0;
  for (int row = 0; row < list.model()->rowCount(); ++row) {
    headers += row_kind(list.model()->index(row, 0)) != FontPickerRowKind::family ? 1 : 0;
  }
  return headers;
}

patchy::ui::FontPickerCombo* type_tool_picker(patchy::ui::MainWindow& window) {
  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  QApplication::processEvents();
  return window.findChild<patchy::ui::FontPickerCombo*>(QStringLiteral("textFontCombo"));
}

// Waits until no Style classification runs in the open popup.
bool wait_for_style_reading(QWidget& popup, QLabel& status, int timeout_ms) {
  QElapsedTimer clock;
  clock.start();
  while (status.isVisible() && clock.elapsed() < timeout_ms) {
    QTest::qWait(20);
  }
  Q_UNUSED(popup);
  return !status.isVisible();
}

void ui_font_picker_recent_section_orders_skips_and_persists() {
  register_test_fonts(TestFontRole::Verdana);
  reset_picker_settings();
  patchy::ui::MainWindow window;
  show_window(window);
  auto* picker = type_tool_picker(window);
  CHECK(picker != nullptr);
  const auto families = listed_families(*picker);
  if (families.size() < 2) {
    patchy::test::skip("fewer than two font families on this machine");
  }
  // Any two installed families (the Linux runner has neither Verdana nor Arial).
  const auto verdana = families.at(1);
  const auto arial = families.at(0);

  // No recent picks yet: no section, no headers.
  {
    auto* popup = open_picker_popup(*picker);
    CHECK(popup != nullptr);
    auto* list = popup->findChild<QListView*>(QStringLiteral("textFontPickerList"));
    CHECK(list != nullptr);
    CHECK(header_rows(*list) == 0);
    popup->close();
    QApplication::processEvents();
  }

  // A popup pick records the family.
  const auto pick = [picker](const QString& family) {
    auto* popup = open_picker_popup(*picker);
    CHECK(popup != nullptr);
    auto* search = popup->findChild<QLineEdit*>(QStringLiteral("textFontPickerSearchEdit"));
    auto* list = popup->findChild<QListView*>(QStringLiteral("textFontPickerList"));
    CHECK(search != nullptr && list != nullptr);
    QTest::keyClicks(search, family);
    QApplication::processEvents();
    CHECK(header_rows(*list) == 0);  // the Recent section hides while searching
    for (int row = 0; row < list->model()->rowCount(); ++row) {
      if (list->model()->index(row, 0).data(Qt::DisplayRole).toString() == family) {
        list->setCurrentIndex(list->model()->index(row, 0));
      }
    }
    QTest::keyClick(search, Qt::Key_Return);
    QApplication::processEvents();
    CHECK(picker->currentText() == family);
  };
  pick(verdana);
  pick(arial);
  pick(verdana);
  CHECK(patchy::ui::stored_recent_font_families() == (QStringList{verdana, arial}));  // newest first, no repeat

  // The stored list caps at eight; a family no longer installed stays stored but never shows.
  const auto missing = QStringLiteral("Patchy Missing Recent Font 569");
  for (int n = 0; n < 9; ++n) {
    patchy::ui::record_recent_font_family(QStringLiteral("Patchy Filler Font %1").arg(n));
  }
  CHECK(patchy::ui::stored_recent_font_families().size() == patchy::ui::kMaxRecentFontFamilies);
  CHECK(!patchy::ui::stored_recent_font_families().contains(verdana));
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QString::fromLatin1(patchy::ui::kFontPickerRecentFamiliesKey),
                      QStringList{verdana, missing, arial});
  }
  {
    const QSignalBlocker blocker(picker);
    picker->setCurrentFont(QFont(verdana));
  }

  auto* popup = open_picker_popup(*picker);
  CHECK(popup != nullptr);
  auto* search = popup->findChild<QLineEdit*>(QStringLiteral("textFontPickerSearchEdit"));
  auto* list = popup->findChild<QListView*>(QStringLiteral("textFontPickerList"));
  CHECK(search != nullptr && list != nullptr);
  auto* model = list->model();
  CHECK(model->rowCount() > 4);
  CHECK(row_kind(model->index(0, 0)) == FontPickerRowKind::recent_header);
  CHECK(model->index(1, 0).data(Qt::DisplayRole).toString() == verdana);
  CHECK(model->index(2, 0).data(Qt::DisplayRole).toString() == arial);
  CHECK(row_kind(model->index(3, 0)) == FontPickerRowKind::all_header);
  CHECK(family_rows(*list, true) == (QStringList{verdana, arial}));
  CHECK(!family_rows(*list, false).contains(missing));
  CHECK(family_rows(*list, false).contains(verdana));  // the full list still has every family
  CHECK((model->flags(model->index(0, 0)) & Qt::ItemIsSelectable) == 0);
  CHECK((model->flags(model->index(3, 0)) & Qt::ItemIsSelectable) == 0);
  // Opens on the current family's Recent row, with the section in view: in the pane above the
  // divider, while the full list under it hides those rows and starts at All Fonts.
  CHECK(list->currentIndex().row() == 1);
  auto* pinned = pinned_list(*popup);
  CHECK(pinned != nullptr && pinned->isVisible());
  CHECK(pinned->model()->rowCount() == 3);
  CHECK(pinned->currentIndex().row() == 1);
  CHECK(row_in_view(*pinned, 0) && row_in_view(*pinned, 1) && row_in_view(*pinned, 2));
  for (int row = 0; row < 3; ++row) {
    CHECK(list->isRowHidden(row));
  }
  CHECK(!list->isRowHidden(3) && !list->isRowHidden(4));
  save_widget_artifact("issue569_font_picker_recent", *popup);

  // Up from the first recent row stays there; Down from the last one skips the All Fonts header.
  QTest::keyClick(search, Qt::Key_Up);
  CHECK(list->currentIndex().row() == 1);
  QTest::keyClick(search, Qt::Key_Down);
  CHECK(list->currentIndex().row() == 2);
  QTest::keyClick(search, Qt::Key_Down);
  CHECK(list->currentIndex().row() == 4);
  CHECK(row_kind(list->currentIndex()) == FontPickerRowKind::family);
  CHECK(!pinned->currentIndex().isValid());  // the highlight left the pane with the current row
  QTest::keyClick(search, Qt::Key_Up);
  CHECK(list->currentIndex().row() == 2);
  CHECK(pinned->currentIndex().row() == 2);
  // A page jump never rests on a header.
  QTest::keyClick(search, Qt::Key_PageUp);
  CHECK(row_kind(list->currentIndex()) == FontPickerRowKind::family);
  popup->close();
  QApplication::processEvents();
  reset_picker_settings();
}

void ui_font_picker_style_and_language_filters_persist() {
  register_test_fonts(TestFontRole::Verdana);
  // A family that is not Sans Serif: without one the Sans Serif filter hides nothing. Run alone,
  // this file's tests register only sans families on Windows.
  register_test_fonts(TestFontRole::Wingdings);
  const StandardPathsTestMode standard_paths_test_mode;  // the style cache goes to a test folder
  patchy::ui::FontStyleIndex::instance().clear();
  reset_picker_settings();
  patchy::ui::record_recent_font_family(QStringLiteral("Arial"));
  patchy::ui::MainWindow window;
  show_window(window);
  auto* picker = type_tool_picker(window);
  CHECK(picker != nullptr);

  auto* popup = open_picker_popup(*picker);
  CHECK(popup != nullptr);
  auto* list = popup->findChild<QListView*>(QStringLiteral("textFontPickerList"));
  auto* style = popup->findChild<QComboBox*>(QStringLiteral("textFontPickerStyleCombo"));
  auto* language = popup->findChild<QComboBox*>(QStringLiteral("textFontPickerLanguageCombo"));
  auto* status = popup->findChild<QLabel*>(QStringLiteral("textFontPickerStatusLabel"));
  CHECK(list != nullptr && style != nullptr && language != nullptr && status != nullptr);
  CHECK(style->currentData().toString() == QStringLiteral("all"));
  CHECK(language->currentData().toString() == QStringLiteral("all"));
  CHECK(style->count() == 10);
  CHECK(language->count() > 1);
  CHECK(style->focusPolicy() == Qt::NoFocus && language->focusPolicy() == Qt::NoFocus);
  const auto all_rows = family_rows(*list, false);
  CHECK(!all_rows.isEmpty());

  // Monospace comes straight from the font database.
  style->setCurrentIndex(style->findData(QStringLiteral("monospace")));
  QApplication::processEvents();
  const auto mono_rows = family_rows(*list, false);
  CHECK(mono_rows.size() < all_rows.size());
  for (const auto& family : mono_rows) {
    CHECK(QFontDatabase::isFixedPitch(family));
  }
  CHECK(!family_rows(*list, true).contains(QStringLiteral("Arial")));  // the filter reaches Recent too

  // Sans Serif reads each family's OS/2 table in timer slices.
  QElapsedTimer clock;
  clock.start();
  style->setCurrentIndex(style->findData(QStringLiteral("sans-serif")));
  CHECK(wait_for_style_reading(*popup, *status, 120000));
  std::cout << "  note: classified " << all_rows.size() << " families in " << clock.elapsed() << " ms\n";
  const auto sans_rows = family_rows(*list, false);
  CHECK(!sans_rows.isEmpty());
  CHECK(sans_rows.size() < all_rows.size());
  auto& index = patchy::ui::FontStyleIndex::instance();
  for (const auto& family : sans_rows) {
    const auto traits = index.cached(family);
    CHECK(traits.has_value() && traits->category == patchy::FontStyleCategory::sans_serif);
  }
  for (const auto& family : {QStringLiteral("Arial"), QStringLiteral("Verdana")}) {
    if (all_rows.contains(family)) {
      CHECK(sans_rows.contains(family));
    }
  }
  // A recent family no longer installed (Arial on the Linux runner) never shows.
  CHECK(family_rows(*list, true) ==
        (all_rows.contains(QStringLiteral("Arial")) ? QStringList{QStringLiteral("Arial")} : QStringList{}));
  if (all_rows.contains(QStringLiteral("Times New Roman"))) {
    CHECK(!sans_rows.contains(QStringLiteral("Times New Roman")));
  }
  // A second pass reads nothing: every family is cached.
  style->setCurrentIndex(style->findData(QStringLiteral("serif")));
  QApplication::processEvents();
  CHECK(!status->isVisible());
  if (all_rows.contains(QStringLiteral("Times New Roman"))) {
    CHECK(family_rows(*list, false).contains(QStringLiteral("Times New Roman")));
  }

  // Language: only families that claim the writing system.
  style->setCurrentIndex(0);
  const auto latin = language->findData(QStringLiteral("Latin"));
  CHECK(latin > 0);
  language->setCurrentIndex(latin);
  QApplication::processEvents();
  const auto latin_families =
      patchy::ui::font_families_without_foundries(QFontDatabase::families(QFontDatabase::Latin));
  const auto latin_rows = family_rows(*list, false);
  CHECK(!latin_rows.isEmpty());
  for (const auto& family : latin_rows) {
    CHECK(latin_families.contains(family));
  }

  // Both choices persist across reopening.
  style->setCurrentIndex(style->findData(QStringLiteral("sans-serif")));
  QApplication::processEvents();
  save_widget_artifact("issue570_font_picker_filters", *popup);
  popup->close();
  QApplication::processEvents();
  CHECK(patchy::ui::app_settings().value(QString::fromLatin1(patchy::ui::kFontPickerStyleFilterKey)).toString() ==
        QStringLiteral("sans-serif"));
  CHECK(patchy::ui::app_settings().value(QString::fromLatin1(patchy::ui::kFontPickerLanguageFilterKey)).toString() ==
        QStringLiteral("Latin"));
  auto* reopened = open_picker_popup(*picker);
  CHECK(reopened != nullptr);
  auto* reopened_style = reopened->findChild<QComboBox*>(QStringLiteral("textFontPickerStyleCombo"));
  auto* reopened_language = reopened->findChild<QComboBox*>(QStringLiteral("textFontPickerLanguageCombo"));
  CHECK(reopened_style->currentData().toString() == QStringLiteral("sans-serif"));
  CHECK(reopened_language->currentData().toString() == QStringLiteral("Latin"));
  reopened->close();
  QApplication::processEvents();

  // The style answers are written to the cache file.
  index.save();
  CHECK(QFileInfo::exists(QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation))
                              .filePath(QStringLiteral("font-style-cache.txt"))));
  index.clear();
  reset_picker_settings();
}

// The popup over its open filter list, composed like the screen shows it (offscreen, the list
// is its own top-level window).
QImage grab_popup_with_open_list(QWidget& popup, QComboBox& combo) {
  auto* list_window = combo.view()->window();
  const auto origin = popup.mapToGlobal(QPoint(0, 0));
  const auto list_origin = list_window->mapToGlobal(QPoint(0, 0)) - origin;
  const QRect bounds = QRect(QPoint(0, 0), popup.size()).united(QRect(list_origin, list_window->size()));
  QImage image(bounds.size(), QImage::Format_ARGB32_Premultiplied);
  image.fill(Qt::transparent);
  QPainter painter(&image);
  painter.drawPixmap(-bounds.topLeft(), popup.grab());
  painter.drawPixmap(list_origin - bounds.topLeft(), list_window->grab());
  painter.end();
  return image;
}

// The divider between Recent and the full list draws its grip in field_border, which stands off
// the popup's background in both schemes (GitHub issue 569 follow-up: field_inset_border sat a
// shade off it in Dark and vanished). The rule that used to sit above "All Fonts" is gone: the
// divider separates the two panes.
void ui_font_picker_recent_separator_reads_in_both_schemes() {
  reset_picker_settings();
  for (const auto scheme : {patchy::ui::ColorScheme::Dark, patchy::ui::ColorScheme::Light}) {
    const auto& palette = patchy::ui::theme(scheme);
    const auto contrast = [&palette](const QColor& grip) {
      return std::abs(qGray(grip.rgb()) - qGray(palette.field_bg_large.rgb()));
    };
    std::cout << "  note: grip contrast " << contrast(palette.field_border) << " (hover "
              << contrast(palette.splitter_hover_bg) << ")\n";
    CHECK(contrast(palette.field_border) >= 35);
  }
  patchy::ui::MainWindow window;
  show_window(window);
  auto* picker = type_tool_picker(window);
  CHECK(picker != nullptr);
  const auto families = listed_families(*picker);
  if (families.size() < 2) {
    patchy::test::skip("fewer than two font families on this machine");
  }
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QString::fromLatin1(patchy::ui::kFontPickerRecentFamiliesKey),
                      QStringList{families.at(1), families.at(0)});
  }
  {
    const QSignalBlocker blocker(picker);
    picker->setCurrentFont(QFont(families.at(1)));
  }
  const auto capture = [picker](const char* name) {
    auto* popup = open_picker_popup(*picker);
    CHECK(popup != nullptr);
    auto* list = popup->findChild<QListView*>(QStringLiteral("textFontPickerList"));
    auto* splitter = popup->findChild<QSplitter*>(QStringLiteral("textFontPickerSplitter"));
    CHECK(list != nullptr && splitter != nullptr);
    CHECK(row_kind(list->model()->index(3, 0)) == FontPickerRowKind::all_header);
    auto* handle = splitter->handle(1);
    CHECK(handle != nullptr && handle->isVisible());
    CHECK(handle->cursor().shape() == Qt::SplitVCursor);
    // The grip is a short bar in the middle of the divider.
    const auto image = handle->grab().toImage();
    const auto grip = patchy::ui::theme().field_border;
    const auto pixel = image.pixelColor(image.width() / 2, image.height() / 2);
    const bool found_grip = std::abs(pixel.red() - grip.red()) <= 6 && std::abs(pixel.green() - grip.green()) <= 6 &&
                            std::abs(pixel.blue() - grip.blue()) <= 6;
    // No rule is drawn in the All Fonts row any more.
    const auto row = list->visualRect(list->model()->index(3, 0));
    const auto rows = list->viewport()->grab().toImage();
    const auto ratio = rows.devicePixelRatio();
    const auto background = patchy::ui::theme().popup_list_bg;
    bool found_rule = false;
    const int x = static_cast<int>(row.center().x() / 2 * ratio);
    for (int y = static_cast<int>(row.top() * ratio); y <= static_cast<int>((row.top() + 5) * ratio); ++y) {
      if (x < rows.width() && y >= 0 && y < rows.height()) {
        const auto at = rows.pixelColor(x, y);
        found_rule = found_rule || std::abs(qGray(at.rgb()) - qGray(background.rgb())) > 6;
      }
    }
    save_widget_artifact(name, *popup);
    CHECK(found_grip);
    CHECK(!found_rule);
    popup->close();
    QApplication::processEvents();
  };
  capture("issue569_separator_dark");
  {
    ColorSchemeRestorer light(patchy::ui::ColorSchemePreference::Light);
    capture("issue569_separator_light");
  }
  reset_picker_settings();
}

// GitHub issue 570 follow-up: both filter lists scroll at a fixed height, Enter in an open list
// only picks that entry (the font popup stays open), and Style offers Other for fonts whose
// files state no style.
void ui_font_picker_filter_lists_scroll_keep_enter_and_offer_other() {
  const StandardPathsTestMode standard_paths_test_mode;  // the style cache goes to a test folder
  patchy::ui::FontStyleIndex::instance().clear();
  reset_picker_settings();
  patchy::ui::MainWindow window;
  show_window(window);
  auto* picker = type_tool_picker(window);
  CHECK(picker != nullptr);
  auto* popup = open_picker_popup(*picker);
  CHECK(popup != nullptr);
  auto* list = popup->findChild<QListView*>(QStringLiteral("textFontPickerList"));
  auto* style = popup->findChild<QComboBox*>(QStringLiteral("textFontPickerStyleCombo"));
  auto* language = popup->findChild<QComboBox*>(QStringLiteral("textFontPickerLanguageCombo"));
  auto* status = popup->findChild<QLabel*>(QStringLiteral("textFontPickerStatusLabel"));
  CHECK(list != nullptr && style != nullptr && language != nullptr && status != nullptr);
  for (auto* combo : {style, language}) {
    CHECK(combo->maxVisibleItems() == patchy::ui::kLongListPopupRows);
    // The sheet hint that makes every style honour maxVisibleItems.
    CHECK(combo->styleSheet().contains(QStringLiteral("combobox-popup: 0")));
  }
  // Other is appended: the stored tokens of the older entries keep their places.
  CHECK(style->count() == 10);
  CHECK(style->itemData(9).toString() == QStringLiteral("other"));
  CHECK(style->itemData(8).toString() == QStringLiteral("variable"));

  const auto press_enter_in_open_list = [popup](QComboBox& combo, int row) {
    combo.showPopup();
    QApplication::processEvents();
    auto* view = combo.view();
    CHECK(view->isVisible());
    view->setCurrentIndex(view->model()->index(row, 0));
    auto* target = QApplication::focusWidget() != nullptr ? QApplication::focusWidget() : view;
    QTest::keyClick(target, Qt::Key_Return);
    QApplication::processEvents();
    CHECK(!view->isVisible());
    CHECK(popup->isVisible());  // the font popup stays open
    CHECK(combo.currentIndex() == row);
  };
  // The first entry (already current) and another one, in both lists.
  press_enter_in_open_list(*style, 0);
  press_enter_in_open_list(*language, 0);
  CHECK(language->count() > 3);
  press_enter_in_open_list(*language, 3);  // the first language: 1 is Sort by Language, 2 a separator
  // Enter sent straight to the list view behaves the same.
  language->showPopup();
  QApplication::processEvents();
  language->view()->setCurrentIndex(language->view()->model()->index(0, 0));
  QTest::keyClick(language->view(), Qt::Key_Enter);
  QApplication::processEvents();
  CHECK(popup->isVisible());
  CHECK(language->currentIndex() == 0);

  // The Language list open over the popup, scrolling, with Other in the Style box.
  style->setCurrentIndex(style->findData(QStringLiteral("other")));
  CHECK(wait_for_style_reading(*popup, *status, 120000));
  language->showPopup();
  QApplication::processEvents();
  if (language->count() > patchy::ui::kLongListPopupRows) {
    CHECK(language->view()->verticalScrollBar()->maximum() > 0);  // scrolls, not screen-tall
  }
  save_image_artifact("issue570_language_list_and_other", grab_popup_with_open_list(*popup, *language));
  language->hidePopup();
  QApplication::processEvents();

  // Other lists exactly the families with no usable style class.
  auto& index = patchy::ui::FontStyleIndex::instance();
  const auto other_rows = family_rows(*list, false);
  for (const auto& family : other_rows) {
    const auto traits = index.cached(family);
    CHECK(traits.has_value() && traits->category == patchy::FontStyleCategory::unknown);
  }
  for (const auto& family : listed_families(*picker)) {
    const auto traits = index.cached(family);
    if (traits.has_value() && traits->category == patchy::FontStyleCategory::unknown) {
      CHECK(other_rows.contains(family));
    }
  }
  std::cout << "  note: " << other_rows.size() << " of " << picker->count() << " families under Other\n";
  popup->close();
  QApplication::processEvents();
  index.clear();
  reset_picker_settings();
}

bool popup_visible() {
  for (auto* widget : QApplication::topLevelWidgets()) {
    if (widget->objectName() == QString::fromLatin1(patchy::ui::kFontPickerPopupObjectName) && widget->isVisible()) {
      return true;
    }
  }
  return false;
}

// The model row of `family` in the given section, or -1.
int family_row(const QListView& list, const QString& family, bool recent) {
  auto* model = list.model();
  for (int row = 0; row < model->rowCount(); ++row) {
    const auto index = model->index(row, 0);
    if (row_kind(index) == FontPickerRowKind::family && index.data(Qt::DisplayRole).toString() == family &&
        index.data(patchy::ui::kFontPickerRecentRowRole).toBool() == recent) {
      return row;
    }
  }
  return -1;
}

// Hovers `position` in the list's viewport the way a real mouse does: the view's hover row (which
// shows the row buttons) and the mouse move the row buttons track.
void hover_list(QListView& list, const QPoint& position) {
  auto* viewport = list.viewport();
  const QPointF global = viewport->mapToGlobal(QPointF(position));
  QHoverEvent hover(QEvent::HoverMove, QPointF(position), global, QPointF(-1, -1));
  QApplication::sendEvent(viewport, &hover);
  QMouseEvent move(QEvent::MouseMove, QPointF(position), global, Qt::NoButton, Qt::NoButton, Qt::NoModifier);
  QApplication::sendEvent(viewport, &move);
  QApplication::processEvents();
}

// In the viewport of the view that shows the row (row_view).
QPoint row_button_center(QListView& list, int row, FontPickerRowButton button) {
  const auto& view = row_view(list, row);
  const auto index = view.model()->index(row, 0);
  return patchy::ui::font_picker_row_button_rect(view.visualRect(index), button,
                                                 index.data(patchy::ui::kFontPickerRecentRowRole).toBool())
      .center();
}

void click_row_button(QListView& list, int row, FontPickerRowButton button) {
  auto& view = row_view(list, row);
  const auto at = row_button_center(list, row, button);
  hover_list(view, at);
  QTest::mouseClick(view.viewport(), Qt::LeftButton, Qt::NoModifier, at);
  QApplication::processEvents();  // the action runs queued
  QApplication::processEvents();
}

// GitHub issue 630: the star at the right of a row toggles a favorite without picking the font or
// closing the popup; a click elsewhere on the row still picks it.
void ui_font_picker_favorite_star_toggles_without_picking() {
  register_test_fonts(TestFontRole::Verdana);
  reset_picker_settings();
  patchy::ui::MainWindow window;
  show_window(window);
  auto* picker = type_tool_picker(window);
  CHECK(picker != nullptr);
  const auto families = listed_families(*picker);
  if (families.size() < 3) {
    patchy::test::skip("fewer than three font families on this machine");
  }
  const auto current = families.at(0);
  {
    const QSignalBlocker blocker(picker);
    picker->setCurrentFont(QFont(current));
  }
  auto* popup = open_picker_popup(*picker);
  CHECK(popup != nullptr);
  auto* list = popup->findChild<QListView*>(QStringLiteral("textFontPickerList"));
  CHECK(list != nullptr);
  list->scrollToTop();
  QApplication::processEvents();
  const auto starred = list->model()->index(1, 0).data(Qt::DisplayRole).toString();
  CHECK(family_row(*list, starred, false) == 1);
  CHECK(!list->model()->index(1, 0).data(patchy::ui::kFontPickerFavoriteRole).toBool());

  click_row_button(*list, 1, FontPickerRowButton::favorite);
  CHECK(popup->isVisible());
  CHECK(picker->currentText() == current);
  CHECK(list->model()->index(1, 0).data(patchy::ui::kFontPickerFavoriteRole).toBool());
  CHECK(patchy::ui::stored_favorite_font_families() == QStringList{starred});
  // The star shows on the hovered row; the favorite's stays filled.
  hover_list(*list, row_button_center(*list, 2, FontPickerRowButton::favorite));
  save_widget_artifact("issue630_font_picker_stars", *popup);
  {
    // The star art and its theme roles in Light too.
    ColorSchemeRestorer light(patchy::ui::ColorSchemePreference::Light);
    QApplication::processEvents();
    CHECK(popup->isVisible());
    hover_list(*list, row_button_center(*list, 2, FontPickerRowButton::favorite));
    save_widget_artifact("issue630_font_picker_stars_light", *popup);
  }
  QApplication::processEvents();

  // A double click on a star toggles it twice, like any toggle button, and picks nothing.
  const auto at = row_button_center(*list, 2, FontPickerRowButton::favorite);
  QTest::mouseDClick(list->viewport(), Qt::LeftButton, Qt::NoModifier, at);
  QApplication::processEvents();
  QApplication::processEvents();
  CHECK(popup->isVisible());
  CHECK(picker->currentText() == current);

  // Clicking the star again removes the favorite.
  click_row_button(*list, 1, FontPickerRowButton::favorite);
  CHECK(!list->model()->index(1, 0).data(patchy::ui::kFontPickerFavoriteRole).toBool());
  CHECK(patchy::ui::stored_favorite_font_families().isEmpty());
  click_row_button(*list, 1, FontPickerRowButton::favorite);
  CHECK(patchy::ui::stored_favorite_font_families() == QStringList{starred});

  // The row outside the star still picks the font and closes the popup.
  const auto row_rect = list->visualRect(list->model()->index(1, 0));
  const QPoint name_point(row_rect.left() + 12, row_rect.center().y());
  hover_list(*list, name_point);
  QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::NoModifier, name_point);
  QApplication::processEvents();
  CHECK(picker->currentText() == starred);
  CHECK(!popup_visible());  // the pick closed the popup
  reset_picker_settings();
}

// GitHub issue 630: the star toggle beside the filters shows only the Favorites section; the
// search and the Style and Language filters still apply inside it; it and the favorites persist.
void ui_font_picker_favorites_view_filters_and_persists() {
  register_test_fonts(TestFontRole::Verdana);
  // MS Gothic on Windows: the monospace family this test needs when this file's tests run alone.
  register_test_fonts(TestFontRole::JapaneseGothic);
  reset_picker_settings();
  patchy::ui::MainWindow window;
  show_window(window);
  auto* picker = type_tool_picker(window);
  CHECK(picker != nullptr);
  QString mono;
  QString proportional;
  for (const auto& family : listed_families(*picker)) {
    if (!mono.isEmpty() && !proportional.isEmpty()) {
      break;
    }
    auto& slot = QFontDatabase::isFixedPitch(family) ? mono : proportional;
    if (slot.isEmpty()) {
      slot = family;
    }
  }
  if (mono.isEmpty() || proportional.isEmpty()) {
    patchy::test::skip("needs a monospace and a proportional font family");
  }
  const auto missing = QStringLiteral("Patchy Missing Favorite Font 630");
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QString::fromLatin1(patchy::ui::kFontPickerFavoriteFamiliesKey),
                      QStringList{mono, missing, proportional});
    settings.setValue(QString::fromLatin1(patchy::ui::kFontPickerRecentFamiliesKey), QStringList{proportional});
  }

  auto* popup = open_picker_popup(*picker);
  CHECK(popup != nullptr);
  auto* list = popup->findChild<QListView*>(QStringLiteral("textFontPickerList"));
  auto* style = popup->findChild<QComboBox*>(QStringLiteral("textFontPickerStyleCombo"));
  auto* search = popup->findChild<QLineEdit*>(QStringLiteral("textFontPickerSearchEdit"));
  auto* favorites = popup->findChild<QToolButton*>(QStringLiteral("textFontPickerFavoritesButton"));
  CHECK(list != nullptr && style != nullptr && search != nullptr && favorites != nullptr);
  CHECK(favorites->isCheckable() && !favorites->isChecked());
  CHECK(favorites->focusPolicy() == Qt::NoFocus);
  CHECK(!favorites->toolTip().isEmpty());
  CHECK(row_kind(list->model()->index(0, 0)) == FontPickerRowKind::recent_header);

  favorites->click();
  QApplication::processEvents();
  auto* model = list->model();
  CHECK(row_kind(model->index(0, 0)) == FontPickerRowKind::favorites_header);
  CHECK(header_rows(*list) == 1);  // no Recent or All Fonts section
  CHECK(family_rows(*list, true).isEmpty());
  auto expected = QStringList{mono, proportional};
  expected.sort(Qt::CaseInsensitive);
  auto shown = family_rows(*list, false);
  shown.sort(Qt::CaseInsensitive);
  CHECK(shown == expected);  // the missing family stays stored but never shows
  for (int row = 1; row < model->rowCount(); ++row) {
    CHECK(model->index(row, 0).data(patchy::ui::kFontPickerFavoriteRole).toBool());
  }
  CHECK(row_kind(list->currentIndex()) == FontPickerRowKind::family);
  save_widget_artifact("issue630_font_picker_favorites_view", *popup);

  // The Style filter applies inside Favorites.
  style->setCurrentIndex(style->findData(QStringLiteral("monospace")));
  QApplication::processEvents();
  CHECK(family_rows(*list, false) == QStringList{mono});
  // So does the search; nothing passing shows the empty note.
  QTest::keyClicks(search, QStringLiteral("zzzz-no-such-font"));
  QApplication::processEvents();
  CHECK(model->rowCount() == 2);
  CHECK(row_kind(model->index(1, 0)) == FontPickerRowKind::empty_note);
  CHECK((model->flags(model->index(1, 0)) & Qt::ItemIsSelectable) == 0);
  // Enter with nothing to pick keeps the popup open and the font unchanged.
  const auto before_enter = picker->currentText();
  QTest::keyClick(search, Qt::Key_Return);
  QApplication::processEvents();
  CHECK(popup->isVisible());
  CHECK(picker->currentText() == before_enter);
  search->clear();
  style->setCurrentIndex(0);
  QApplication::processEvents();

  // Unstarring in the Favorites view takes the row out at once; the popup stays open.
  const int mono_row = family_row(*list, mono, false);
  CHECK(mono_row > 0);
  click_row_button(*list, mono_row, FontPickerRowButton::favorite);
  CHECK(popup->isVisible());
  CHECK(family_rows(*list, false) == QStringList{proportional});
  CHECK(patchy::ui::stored_favorite_font_families() == (QStringList{missing, proportional}));

  // The toggle persists across reopening.
  popup->close();
  QApplication::processEvents();
  CHECK(patchy::ui::app_settings().value(QString::fromLatin1(patchy::ui::kFontPickerFavoritesOnlyKey)).toBool());
  auto* reopened = open_picker_popup(*picker);
  CHECK(reopened != nullptr);
  auto* reopened_list = reopened->findChild<QListView*>(QStringLiteral("textFontPickerList"));
  auto* reopened_favorites = reopened->findChild<QToolButton*>(QStringLiteral("textFontPickerFavoritesButton"));
  CHECK(reopened_list != nullptr && reopened_favorites != nullptr);
  CHECK(reopened_favorites->isChecked());
  CHECK(row_kind(reopened_list->model()->index(0, 0)) == FontPickerRowKind::favorites_header);
  CHECK(family_rows(*reopened_list, false) == QStringList{proportional});

  // No favorites at all: the note says how to add one.
  click_row_button(*reopened_list, family_row(*reopened_list, proportional, false), FontPickerRowButton::favorite);
  CHECK(reopened_list->model()->rowCount() == 2);
  CHECK(row_kind(reopened_list->model()->index(1, 0)) == FontPickerRowKind::empty_note);
  save_widget_artifact("issue630_font_picker_favorites_empty", *reopened);

  // Off again: Recent and All Fonts are back.
  reopened_favorites->click();
  QApplication::processEvents();
  CHECK(row_kind(reopened_list->model()->index(0, 0)) == FontPickerRowKind::recent_header);
  CHECK(family_rows(*reopened_list, false).size() == listed_families(*picker).size());
  CHECK(!patchy::ui::app_settings().value(QString::fromLatin1(patchy::ui::kFontPickerFavoritesOnlyKey)).toBool());
  reopened->close();
  QApplication::processEvents();
  reset_picker_settings();
}

// GitHub issue 569 follow-up: the x on a Recent row takes the font out of the saved Recent list
// without picking it or closing the popup; the section hides once it is empty.
void ui_font_picker_recent_remove_button_keeps_popup_open() {
  register_test_fonts(TestFontRole::Verdana);
  reset_picker_settings();
  patchy::ui::MainWindow window;
  show_window(window);
  auto* picker = type_tool_picker(window);
  CHECK(picker != nullptr);
  const auto families = listed_families(*picker);
  if (families.size() < 3) {
    patchy::test::skip("fewer than three font families on this machine");
  }
  const auto first = families.at(1);
  const auto second = families.at(2);
  const auto current = families.at(0);
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QString::fromLatin1(patchy::ui::kFontPickerRecentFamiliesKey), QStringList{first, second});
  }
  {
    const QSignalBlocker blocker(picker);
    picker->setCurrentFont(QFont(current));
  }
  auto* popup = open_picker_popup(*picker);
  CHECK(popup != nullptr);
  auto* list = popup->findChild<QListView*>(QStringLiteral("textFontPickerList"));
  CHECK(list != nullptr);
  list->scrollToTop();
  QApplication::processEvents();
  CHECK(family_rows(*list, true) == (QStringList{first, second}));
  // Only Recent rows have the remove button.
  const int all_row = family_row(*list, first, false);
  CHECK(all_row > 0);
  CHECK(patchy::ui::font_picker_row_button_rect(list->visualRect(list->model()->index(all_row, 0)),
                                                FontPickerRowButton::remove_recent, false)
            .isEmpty());
  // The x and the star sit side by side inside the row, which is in the pane above the divider.
  auto* pinned = pinned_list(*popup);
  CHECK(pinned != nullptr && pinned->isVisible() && &row_view(*list, 1) == pinned);
  const auto recent_rect = pinned->visualRect(pinned->model()->index(1, 0));
  const auto x_rect =
      patchy::ui::font_picker_row_button_rect(recent_rect, FontPickerRowButton::remove_recent, true);
  const auto star_rect = patchy::ui::font_picker_row_button_rect(recent_rect, FontPickerRowButton::favorite, true);
  CHECK(recent_rect.contains(x_rect) && recent_rect.contains(star_rect));
  CHECK(!x_rect.intersects(star_rect) && star_rect.right() < x_rect.left());
  hover_list(*pinned, x_rect.center());
  save_widget_artifact("issue569_font_picker_recent_remove", *popup);

  click_row_button(*list, 1, FontPickerRowButton::remove_recent);
  CHECK(popup->isVisible());
  CHECK(picker->currentText() == current);
  CHECK(patchy::ui::stored_recent_font_families() == QStringList{second});
  CHECK(family_rows(*list, true) == QStringList{second});
  CHECK(family_rows(*list, false).contains(first));  // still in All Fonts
  CHECK(pinned->isVisible() && pinned->model()->rowCount() == 2);  // the pane shrank to its rows

  click_row_button(*list, 1, FontPickerRowButton::remove_recent);
  CHECK(popup->isVisible());
  CHECK(patchy::ui::stored_recent_font_families().isEmpty());
  CHECK(header_rows(*list) == 0);  // the section is gone
  CHECK(!pinned->isVisible());     // and its pane with it
  // Keyboard navigation still works.
  auto* search = popup->findChild<QLineEdit*>(QStringLiteral("textFontPickerSearchEdit"));
  CHECK(search != nullptr);
  QTest::keyClick(search, Qt::Key_Down);
  CHECK(row_kind(list->currentIndex()) == FontPickerRowKind::family);
  popup->close();
  QApplication::processEvents();
  reset_picker_settings();
}

// GitHub issue 647: while searching, a line under the list counts the matches the Style or
// Language filter hides; clicking it sets both filters to All.
void ui_font_picker_hidden_matches_hint_counts_and_resets() {
  register_test_fonts(TestFontRole::Verdana);
  reset_picker_settings();
  patchy::ui::MainWindow window;
  show_window(window);
  auto* picker = type_tool_picker(window);
  CHECK(picker != nullptr);

  auto* popup = open_picker_popup(*picker);
  CHECK(popup != nullptr);
  auto* search = popup->findChild<QLineEdit*>(QStringLiteral("textFontPickerSearchEdit"));
  auto* list = popup->findChild<QListView*>(QStringLiteral("textFontPickerList"));
  auto* style = popup->findChild<QComboBox*>(QStringLiteral("textFontPickerStyleCombo"));
  auto* language = popup->findChild<QComboBox*>(QStringLiteral("textFontPickerLanguageCombo"));
  auto* hint = popup->findChild<QToolButton*>(QStringLiteral("textFontPickerHiddenMatchesButton"));
  CHECK(search != nullptr && list != nullptr && style != nullptr && language != nullptr && hint != nullptr);
  CHECK(hint->isHidden());
  CHECK(hint->focusPolicy() == Qt::NoFocus);

  // Monospace reads no font tables, so the expected count is known up front.
  auto& index = patchy::ui::FontStyleIndex::instance();
  const auto families = listed_families(*picker);
  const auto hidden_by_monospace = [&](const QString& text) {
    int hidden = 0;
    for (const auto& family : families) {
      if (family.contains(text, Qt::CaseInsensitive) &&
          !index.matches(patchy::ui::FontStyleFilter::monospace, family, {})) {
        ++hidden;
      }
    }
    return hidden;
  };
  // A family that is not monospace: searching its whole name finds at least that one.
  QString proportional;
  for (const auto& family : families) {
    if (!index.matches(patchy::ui::FontStyleFilter::monospace, family, {})) {
      proportional = family;
      break;
    }
  }
  if (proportional.isEmpty()) {
    patchy::test::skip("no proportional font family on this machine");
  }

  // All Styles hides nothing, so no hint.
  QTest::keyClicks(search, proportional);
  QApplication::processEvents();
  CHECK(hint->isHidden());
  CHECK(family_rows(*list, false).contains(proportional));

  // Monospace hides it: the hint counts every hidden match.
  style->setCurrentIndex(style->findData(QStringLiteral("monospace")));
  QApplication::processEvents();
  CHECK(!family_rows(*list, false).contains(proportional));
  const int expected = hidden_by_monospace(proportional);
  CHECK(expected >= 1);
  CHECK(!hint->isHidden());
  CHECK(hint->text().contains(QString::number(expected)));
  for (const auto& family : families) {
    std::cout << "  note: family \"" << family.toStdString() << "\" monospace "
              << index.matches(patchy::ui::FontStyleFilter::monospace, family, {}) << "\n";
  }
  std::cout << "  note: \"" << proportional.toStdString() << "\" hint: " << hint->text().toStdString() << "\n";

  // No search, no hint, even with a filter on.
  search->clear();
  QApplication::processEvents();
  CHECK(hint->isHidden());
  // A search nothing matches: no hint.
  QTest::keyClicks(search, QStringLiteral("zz no such font 647"));
  QApplication::processEvents();
  CHECK(hint->isHidden());

  // A short search, as in the report, for the screenshot: the first letter that both lists
  // monospace families and hides others.
  QString letter;
  for (char c = 'a'; c <= 'z' && letter.isEmpty(); ++c) {
    const auto candidate = QString(QLatin1Char(c));
    int shown = 0;
    for (const auto& family : families) {
      shown += family.contains(candidate, Qt::CaseInsensitive) &&
                       index.matches(patchy::ui::FontStyleFilter::monospace, family, {})
                   ? 1
                   : 0;
    }
    if (shown > 0 && hidden_by_monospace(candidate) > 0) {
      letter = candidate;
    }
  }
  if (!letter.isEmpty()) {
    search->clear();
    QTest::keyClicks(search, letter);
    QApplication::processEvents();
    CHECK(!family_rows(*list, false).isEmpty());
    CHECK(!hint->isHidden());
    CHECK(hint->text().contains(QString::number(hidden_by_monospace(letter))));
    save_widget_artifact("issue647_font_picker_hidden_matches", *popup);
  } else {
    std::cout << "  note: no search letter both lists and hides fonts here; no screenshot\n";
  }

  // Clicking the hint sets Style and Language to All and lists the hidden matches.
  search->clear();
  QTest::keyClicks(search, proportional);
  const auto latin = language->findData(QStringLiteral("Latin"));
  if (latin > 0) {
    language->setCurrentIndex(latin);
  }
  QApplication::processEvents();
  CHECK(!hint->isHidden());
  QTest::mouseClick(hint, Qt::LeftButton);
  QApplication::processEvents();
  CHECK(style->currentData().toString() == QStringLiteral("all"));
  CHECK(language->currentData().toString() == QStringLiteral("all"));
  CHECK(hint->isHidden());
  CHECK(family_rows(*list, false).contains(proportional));
  CHECK(search->text() == proportional);
  CHECK(popup->isVisible());
  popup->close();
  QApplication::processEvents();
  reset_picker_settings();
}

// Qt's Linux font database lists a family two foundries install as "Arial [TMC ]" and
// "Arial [Mono]" (GitHub issue 646 follow-up); the helper the picker, the family lookup and the
// stored Recent and Favorites lists share drops that suffix. Synthetic names: no Linux fonts needed.
void ui_font_family_without_foundry_strips_qt_suffix() {
  using patchy::ui::font_family_without_foundry;
  CHECK(font_family_without_foundry(QStringLiteral("Arial [TMC ]")) == QStringLiteral("Arial"));
  CHECK(font_family_without_foundry(QStringLiteral("Arial Black [MONO]")) == QStringLiteral("Arial Black"));
  CHECK(font_family_without_foundry(QStringLiteral("C059 [UKWN]")) == QStringLiteral("C059"));
  CHECK(font_family_without_foundry(QStringLiteral("Nimbus Mono PS [urw]")) == QStringLiteral("Nimbus Mono PS"));
  CHECK(font_family_without_foundry(QStringLiteral("Roboto Mono [GOOG] ")) == QStringLiteral("Roboto Mono"));
  // Only a trailing bracketed part after a space is a foundry.
  CHECK(font_family_without_foundry(QStringLiteral("Foo [Bar] Baz")) == QStringLiteral("Foo [Bar] Baz"));
  CHECK(font_family_without_foundry(QStringLiteral("[Foo]")) == QStringLiteral("[Foo]"));
  CHECK(font_family_without_foundry(QStringLiteral("Foo[Bar]")) == QStringLiteral("Foo[Bar]"));
  CHECK(font_family_without_foundry(QStringLiteral("Arial")) == QStringLiteral("Arial"));
  CHECK(font_family_without_foundry(QString()).isEmpty());
  // A family whose own name ends in brackets loses them, as in Qt's own matching.
  CHECK(font_family_without_foundry(QStringLiteral("Foo [Bar]")) == QStringLiteral("Foo"));

  const QStringList listed{QStringLiteral("Arial [TMC ]"), QStringLiteral("Arial [Mono]"),
                           QStringLiteral("Arial Black [TMC ]"), QStringLiteral("Arial Black [MONO]"),
                           QStringLiteral("C059 [UKWN]"), QStringLiteral("C059 [urw]"), QStringLiteral("Courier New"),
                           QString(), QStringLiteral("courier new")};
  CHECK(patchy::ui::font_families_without_foundries(listed) ==
        (QStringList{QStringLiteral("Arial"), QStringLiteral("Arial Black"), QStringLiteral("C059"),
                     QStringLiteral("Courier New")}));
}

// The picker lists a family several foundries install once, under its plain name; picking it
// reports the plain family; Recent and Favorites saved with a suffix read back plain; and a
// document's suffixed family resolves to the installed plain one.
void ui_font_picker_lists_plain_family_names() {
  register_test_fonts(TestFontRole::Verdana);
  reset_picker_settings();
  QWidget host;
  auto* picker = new patchy::ui::FontPickerCombo(&host);
  host.resize(300, 60);
  host.show();
  QApplication::processEvents();
  const auto families = listed_families(*picker);
  if (families.size() < 2) {
    patchy::test::skip("fewer than two font families on this machine");
  }
  const auto first = families.at(0);
  const auto second = families.at(1);
  CHECK(!first.isEmpty() && !second.isEmpty() && first != second);

  // The database as Qt's Linux FreeType database lists it when two foundries install `first`.
  auto* model = qobject_cast<QStringListModel*>(picker->model());
  CHECK(model != nullptr);
  model->setStringList({first + QStringLiteral(" [TMC ]"), first + QStringLiteral(" [Mono]"), second});
  CHECK(picker->itemText(0) == first);
  CHECK(picker->itemText(1) == first);
  CHECK(picker->findText(first, Qt::MatchExactly | Qt::MatchCaseSensitive) == 0);
  // The second copy is disabled: the closed control's arrow keys and wheel step over it.
  CHECK(model->flags(model->index(0, 0)).testFlag(Qt::ItemIsEnabled));
  CHECK(!model->flags(model->index(1, 0)).testFlag(Qt::ItemIsEnabled));
  CHECK(model->flags(model->index(2, 0)).testFlag(Qt::ItemIsEnabled));

  {
    auto* popup = open_picker_popup(*picker);
    CHECK(popup != nullptr);
    auto* list = popup->findChild<QListView*>(QStringLiteral("textFontPickerList"));
    CHECK(list != nullptr);
    CHECK(family_rows(*list, false) == (QStringList{first, second}));
    // Picking the plain row reports the plain family.
    for (int row = 0; row < list->model()->rowCount(); ++row) {
      if (list->model()->index(row, 0).data(Qt::DisplayRole).toString() == first) {
        list->setCurrentIndex(list->model()->index(row, 0));
      }
    }
    auto* search = popup->findChild<QLineEdit*>(QStringLiteral("textFontPickerSearchEdit"));
    CHECK(search != nullptr);
    QTest::keyClick(search, Qt::Key_Return);
    QApplication::processEvents();
  }
  CHECK(picker->currentText() == first);
  CHECK(picker->currentFont().families().value(0) == first);
  CHECK(patchy::ui::stored_recent_font_families() == QStringList{first});

  // Lists saved with Qt's suffix (before the fix) map to the plain names, once each.
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QString::fromLatin1(patchy::ui::kFontPickerRecentFamiliesKey),
                      QStringList{second + QStringLiteral(" [urw]"), first + QStringLiteral(" [TMC ]"), first});
    settings.setValue(QString::fromLatin1(patchy::ui::kFontPickerFavoriteFamiliesKey),
                      QStringList{first + QStringLiteral(" [Mono]"), first + QStringLiteral(" [TMC ]")});
    settings.sync();
  }
  CHECK(patchy::ui::stored_recent_font_families() == (QStringList{second, first}));
  CHECK(patchy::ui::stored_favorite_font_families() == QStringList{first});
  patchy::ui::remove_recent_font_family(second + QStringLiteral(" [urw]"));
  CHECK(patchy::ui::stored_recent_font_families() == QStringList{first});
  CHECK(!patchy::ui::set_favorite_font_family(first + QStringLiteral(" [TMC ]"), false));
  CHECK(patchy::ui::stored_favorite_font_families().isEmpty());

  // A document or preset that stored the suffixed name resolves to the installed family.
  CHECK(patchy::ui::available_text_family_match(first + QStringLiteral(" [TMC ]")) == std::optional<QString>(first));
  CHECK(patchy::ui::canonical_text_display_family(first + QStringLiteral(" [TMC ]")) == first);
  reset_picker_settings();
}

// The same on this machine's real font database, where it lists a family two foundries install
// with Qt's suffix (Linux: "C059 [UKWN]", "C059 [urw]"). Saves the popup for review as
// test-artifacts/font_picker_foundry_duplicates.png.
void ui_font_picker_foundry_duplicates_review_capture() {
  QStringList suffixed;
  for (const auto& family : QFontDatabase::families()) {
    if (patchy::ui::font_family_without_foundry(family) != family) {
      suffixed.append(family);
    }
  }
  if (suffixed.isEmpty()) {
    patchy::test::skip("no font family on this machine is installed from two foundries");
  }
  reset_picker_settings();
  QWidget host;
  auto* picker = new patchy::ui::FontPickerCombo(&host);
  host.resize(300, 60);
  host.show();
  QApplication::processEvents();
  for (int row = 0; row < picker->count(); ++row) {
    CHECK(patchy::ui::font_family_without_foundry(picker->itemText(row)) == picker->itemText(row));
  }
  QString search_text = patchy::ui::font_family_without_foundry(suffixed.front()).section(QLatin1Char(' '), 0, 0);
  for (const auto& family : suffixed) {
    if (family.startsWith(QStringLiteral("Nimbus"))) {
      search_text = QStringLiteral("Nimbus");
      break;
    }
  }
  auto* popup = open_picker_popup(*picker);
  CHECK(popup != nullptr);
  auto* list = popup->findChild<QListView*>(QStringLiteral("textFontPickerList"));
  auto* search = popup->findChild<QLineEdit*>(QStringLiteral("textFontPickerSearchEdit"));
  CHECK(list != nullptr && search != nullptr);
  QTest::keyClicks(search, search_text);
  QApplication::processEvents();
  const auto rows = family_rows(*list, false);
  CHECK(!rows.isEmpty());
  CHECK(rows.size() == QSet<QString>(rows.cbegin(), rows.cend()).size());
  for (const auto& family : rows) {
    CHECK(!family.contains(QLatin1Char('[')));
  }
  QTest::qWait(50);
  std::filesystem::create_directories("test-artifacts");
  CHECK(popup->grab().save(QStringLiteral("test-artifacts/font_picker_foundry_duplicates.png")));
  popup->close();
  QApplication::processEvents();
  reset_picker_settings();
}

// "Show font names in English" (GitHub issue 691). Turns the option off again however a test
// ends: the shared name table is cached per process.
struct EnglishFontNamesOff {
  EnglishFontNamesOff() { patchy::ui::set_stored_show_font_names_in_english(false); }
  ~EnglishFontNamesOff() {
    patchy::ui::set_stored_show_font_names_in_english(false);
    auto settings = patchy::ui::app_settings();
    settings.remove(QString::fromLatin1(patchy::ui::kShowFontNamesInEnglishKey));
    settings.sync();
  }
};

struct NameRecord {
  quint16 platform;
  quint16 encoding;
  quint16 language;
  quint16 name_id;
  QString text;
};

// An OpenType `name` table holding `records` (Macintosh strings as Latin-1, the rest UTF-16BE).
QByteArray name_table_with(const std::vector<NameRecord>& records) {
  QByteArray strings;
  QByteArray table;
  const auto put_u16 = [](QByteArray& out, quint16 value) {
    out.append(static_cast<char>(value >> 8));
    out.append(static_cast<char>(value & 0xff));
  };
  put_u16(table, 0);
  put_u16(table, static_cast<quint16>(records.size()));
  put_u16(table, static_cast<quint16>(6 + 12 * records.size()));
  for (const auto& record : records) {
    QByteArray encoded;
    if (record.platform == 1) {
      encoded = record.text.toLatin1();
    } else {
      for (const auto ch : record.text) {
        put_u16(encoded, ch.unicode());
      }
    }
    put_u16(table, record.platform);
    put_u16(table, record.encoding);
    put_u16(table, record.language);
    put_u16(table, record.name_id);
    put_u16(table, static_cast<quint16>(encoded.size()));
    put_u16(table, static_cast<quint16>(strings.size()));
    strings.append(encoded);
  }
  return table + strings;
}

// The English name a face's own name table gives for the family the database lists: the record
// kind the family was listed under answers first, native names filed as English are passed over,
// and the PostScript name is the last resort.
void ui_font_english_name_comes_from_the_name_table() {
  using patchy::ui::english_family_name_from_name_table;
  using patchy::ui::font_name_is_latin;
  const auto yahei = QStringLiteral("\u5fae\u8f6f\u96c5\u9ed1");                    // Microsoft YaHei, zh-CN
  const auto yu_gothic = QStringLiteral("\u6e38\u30b4\u30b7\u30c3\u30af");          // Yu Gothic, ja
  const auto yu_gothic_medium = yu_gothic + QStringLiteral(" Medium");
  const auto lanting = QStringLiteral("\u65b9\u6b63\u5170\u4ead\u9ed1");
  const auto hiragino = QStringLiteral("\u30d2\u30e9\u30ae\u30ce\u89d2\u30b4\u30b7\u30c3\u30af");

  CHECK(font_name_is_latin(QString()));
  CHECK(font_name_is_latin(QStringLiteral("Arial")));
  CHECK(font_name_is_latin(QStringLiteral("Noto Sans CJK JP")));
  CHECK(font_name_is_latin(QStringLiteral("\u010ce\u0161tina Sans 2.0")));
  CHECK(!font_name_is_latin(yahei));
  CHECK(!font_name_is_latin(yu_gothic_medium));
  CHECK(!font_name_is_latin(QStringLiteral("\u0420\u0443\u0441\u0441\u043a\u0438\u0439 Sans")));

  // The Windows en-US family record.
  CHECK(english_family_name_from_name_table(name_table_with({
            {3, 1, 0x0804, 1, yahei},
            {3, 1, 0x0409, 1, QStringLiteral("Microsoft YaHei")},
            {3, 1, 0x0409, 6, QStringLiteral("MicrosoftYaHei")},
        }), yahei) == QStringLiteral("Microsoft YaHei"));

  // A family listed by its GDI family (id 1) keeps that level; the typographic family (id 16)
  // answers for a family listed by it.
  const auto yu_table = name_table_with({
      {3, 1, 0x0411, 1, yu_gothic_medium},
      {3, 1, 0x0409, 1, QStringLiteral("Yu Gothic Medium")},
      {3, 1, 0x0411, 16, yu_gothic},
      {3, 1, 0x0409, 16, QStringLiteral("Yu Gothic")},
      {3, 1, 0x0409, 6, QStringLiteral("YuGothic-Medium")},
  });
  CHECK(english_family_name_from_name_table(yu_table, yu_gothic_medium) == QStringLiteral("Yu Gothic Medium"));
  CHECK(english_family_name_from_name_table(yu_table, yu_gothic) == QStringLiteral("Yu Gothic"));

  // No family record in Latin script: the PostScript name.
  CHECK(english_family_name_from_name_table(name_table_with({
            {3, 1, 0x0804, 1, lanting},
            {3, 1, 0x0409, 6, QStringLiteral("FZLTHK--GBK1-0")},
        }), lanting) == QStringLiteral("FZLTHK--GBK1-0"));

  // A native name filed under en-US is no English name.
  CHECK(english_family_name_from_name_table(name_table_with({
            {3, 1, 0x0409, 1, lanting},
            {3, 1, 0x0804, 1, lanting},
            {3, 1, 0x0409, 6, QStringLiteral("FZLanTingHei")},
        }), lanting) == QStringLiteral("FZLanTingHei"));

  // A Latin name under another language, and a Macintosh English record.
  CHECK(english_family_name_from_name_table(name_table_with({
            {3, 1, 0x0804, 1, lanting},
            {3, 1, 0x0407, 1, QStringLiteral("FZ LanTing Hei")},
        }), lanting) == QStringLiteral("FZ LanTing Hei"));
  CHECK(english_family_name_from_name_table(name_table_with({
            {3, 1, 0x0411, 1, hiragino},
            {1, 0, 0, 1, QStringLiteral("Hiragino Sans")},
        }), hiragino) == QStringLiteral("Hiragino Sans"));
  // A Macintosh record in a Japanese encoding is not read as Latin-1.
  CHECK(english_family_name_from_name_table(name_table_with({
            {3, 1, 0x0411, 1, hiragino},
            {1, 1, 11, 1, QStringLiteral("\u00e3\u00e9\u00ee")},
        }), hiragino).isEmpty());

  // A Windows record in a legacy code page (PRC, Big5) is read for ASCII only (GitHub issue 691
  // follow-up): stored one character per 16-bit unit, or two bytes packed into each unit ("Ke",
  // "Ya", "nT", "ia", "n" here). Anything else in it is passed over.
  CHECK(english_family_name_from_name_table(name_table_with({
            {3, 1, 0x0804, 1, yahei},
            {3, 3, 0x0804, 1, QStringLiteral("KeYanKeTian")},
        }), yahei) == QStringLiteral("KeYanKeTian"));
  CHECK(english_family_name_from_name_table(name_table_with({
            {3, 3, 0x0804, 1, QStringLiteral("\u4b65\u5961\u6e54\u6961\u6e00")},
            {3, 1, 0x0804, 1, yahei},
        }), yahei) == QStringLiteral("KeYanTian"));
  CHECK(english_family_name_from_name_table(name_table_with({
            {3, 1, 0x0804, 1, yahei},
            {3, 4, 0x0404, 1, QStringLiteral("\u00c4\u00e3")},  // Big5 bytes C4 E3: not ASCII
            {3, 3, 0x0804, 6, QStringLiteral("\u4b65\u8140")},  // a GBK lead byte
        }), yahei).isEmpty());
  // A Windows en-US record outranks a legacy one; a Macintosh Chinese record with ASCII text counts.
  CHECK(english_family_name_from_name_table(name_table_with({
            {3, 3, 0x0804, 1, QStringLiteral("Legacy Name")},
            {3, 1, 0x0409, 1, QStringLiteral("Unicode Name")},
            {3, 1, 0x0804, 1, yahei},
        }), yahei) == QStringLiteral("Unicode Name"));
  CHECK(english_family_name_from_name_table(name_table_with({
            {3, 1, 0x0804, 1, yahei},
            {1, 25, 33, 1, QStringLiteral("Ke Yan Ke Tian")},
        }), yahei) == QStringLiteral("Ke Yan Ke Tian"));

  // GitHub issue 691 follow-up 2 (KeYanKeTianKeAiTi-2.ttf's layout): the Windows en-US and zh-CN
  // records hold the Chinese name, a Macintosh Chinese record holds GB2312 bytes, and the
  // Macintosh Roman records hold the Latin name, which wins.
  {
    const auto keyan = QStringLiteral("\u53ef\u76d0\u53ef\u751c\u53ef\u7231\u4f53");
    const auto keyan_table = name_table_with({
        {1, 0, 0, 1, QStringLiteral("AaKYKTKAT")},
        {1, 0, 0, 6, QStringLiteral("AaKYKTKAT")},
        {1, 25, 33, 1, QStringLiteral("Aa¿ÉÑÎ¿É (·Ç)")},
        {3, 1, 0x0409, 1, keyan},
        {3, 1, 0x0409, 6, QStringLiteral("AaKYKTKAT")},
        {3, 1, 0x0804, 1, keyan},
    });
    CHECK(english_family_name_from_name_table(keyan_table, keyan) == QStringLiteral("AaKYKTKAT"));
    // The same table answers nothing more for the Latin name a database lists it under too.
    CHECK(english_family_name_from_name_table(keyan_table, QStringLiteral("AaKYKTKAT")).isEmpty());
  }

  // Nothing to offer: only the listed name, or no table at all.
  CHECK(english_family_name_from_name_table(name_table_with({{3, 1, 0x0804, 1, yahei}}), yahei).isEmpty());
  CHECK(english_family_name_from_name_table(QByteArray(), yahei).isEmpty());
  CHECK(english_family_name_from_name_table(QByteArray("\x00\x00\x00\x09", 4), yahei).isEmpty());
}

// The same on a real font: a Japanese system face lists its family in Japanese and in English.
void ui_font_english_name_reads_a_system_font_if_available() {
  register_test_fonts(TestFontRole::JapaneseGothic);
  for (const auto& family : QFontDatabase::families(QFontDatabase::Japanese)) {
    const auto raw = QRawFont::fromFont(QFont(family));
    if (!raw.isValid()) {
      continue;
    }
    const auto table = raw.fontTable("name");
    QString native;
    QString english;
    for (const auto& record : patchy::ui::opentype_name_records(table)) {
      if (record.platform != 3 || record.name_id != 1) {
        continue;
      }
      if (record.language == 0x0409) {
        english = record.text;
      } else if (!patchy::ui::font_name_is_latin(record.text)) {
        native = record.text;
      }
    }
    if (native.isEmpty() || english.isEmpty() || !patchy::ui::font_name_is_latin(english)) {
      continue;
    }
    CHECK(patchy::ui::english_family_name_from_name_table(table, native) == english);
    std::cout << "  note: " << family.toStdString() << " lists a native family name and \"" << english.toStdString()
              << "\"\n";
    return;
  }
  patchy::test::skip("no registered font carries a family name in two scripts");
}

// GitHub issue 691 follow-up 2: KeYanKeTianKeAiTi-2.ttf (a personal-use font, so a local
// fixture only) names its family in Chinese in both Windows records, en-US included, and in
// Latin ("AaKYKTKAT") in its Macintosh Roman records. Qt's Linux database lists it twice, as
// 可盐可甜可爱体 (style Regular) and AaKYKTKAT (style 常规); Windows lists the Chinese name only.
// Either way the picker shows one row, AaKYKTKAT, that search finds by both names.
void ui_font_english_name_of_keyankeitian_if_available() {
  const auto path = patchy::test::local_fixtures_root() / "fonts" / "KeYanKeTianKeAiTi-2.ttf";
  if (!std::filesystem::exists(path)) {
    patchy::test::skip("optional fixture missing: local-test-fixtures/fonts/KeYanKeTianKeAiTi-2.ttf");
  }
  const auto english = QStringLiteral("AaKYKTKAT");
  const auto chinese = QStringLiteral("\u53ef\u76d0\u53ef\u751c\u53ef\u7231\u4f53");
  // The file's own name table, whatever the font database makes of it.
  const QRawFont file_face(patchy::ui::to_qstring(path), 12);
  CHECK(file_face.isValid());
  CHECK(patchy::ui::english_family_name_from_name_table(file_face.fontTable("name"), chinese) == english);

  reset_picker_settings();
  const EnglishFontNamesOff option_off;
  const int id = QFontDatabase::addApplicationFont(patchy::ui::to_qstring(path));
  CHECK(id >= 0);
  if (id < 0) {
    return;
  }
  const auto registered = QFontDatabase::applicationFontFamilies(id);
  const auto listed = patchy::ui::font_families_without_foundries(QFontDatabase::families());
  QStringList ours;
  for (const auto& family : listed) {
    if (registered.contains(family, Qt::CaseInsensitive)) {
      ours.append(family);
    }
  }
  if (!ours.contains(chinese)) {
    // The offscreen platform on Windows lists application fonts by FreeType's ASCII family name,
    // here seven question marks; the windows platform lists the Chinese name.
    std::cout << "  note: this font database does not list the Chinese family name; the picker part is not run\n";
    QFontDatabase::removeApplicationFont(id);
    return;
  }
  std::cout << "  note: the database lists " << ours.join(QStringLiteral(" | ")).toStdString() << "\n";
  patchy::ui::set_stored_show_font_names_in_english(true);
  const auto& names = patchy::ui::font_display_names();
  const auto row = names.row_family(chinese);
  for (const auto& family : ours) {
    CHECK(names.display_name(family) == english);
    CHECK(names.row_family(family) == row);
  }
  const auto rows = names.without_twins(listed);
  CHECK(rows.count(row) == 1);
  for (const auto& family : ours) {
    CHECK(family == row || !rows.contains(family));
  }
  CHECK(names.family_for_display_name(english) == row);
  CHECK(names.matches_search(row, QStringLiteral("KYKT")));
  CHECK(names.matches_search(row, chinese.left(3)));

  // The picker: one AaKYKTKAT row, found by either name, and a document's Chinese family opens
  // on it.
  {
    QWidget host;
    auto* picker = new patchy::ui::FontPickerCombo(&host);
    host.setGeometry(320, 240, 300, 60);
    host.show();
    QApplication::processEvents();
    picker->setCurrentFont(QFont(chinese));
    CHECK(picker->currentText() == english);
    auto* popup = open_picker_popup(*picker);
    CHECK(popup != nullptr);
    auto* list = popup != nullptr ? popup->findChild<QListView*>(QStringLiteral("textFontPickerList")) : nullptr;
    auto* search = popup != nullptr ? popup->findChild<QLineEdit*>(QStringLiteral("textFontPickerSearchEdit")) : nullptr;
    CHECK(list != nullptr && search != nullptr);
    if (list != nullptr && search != nullptr) {
      CHECK(list->currentIndex().data(Qt::DisplayRole).toString() == row);
      CHECK(list->currentIndex().data(patchy::ui::kFontPickerShownNameRole).toString() == english);
      for (const auto& text : {chinese.left(3), QStringLiteral("aakykt")}) {
        search->setText(text);  // QTest::keyClicks takes ASCII only
        QApplication::processEvents();
        CHECK(family_rows(*list, false) == QStringList{row});
      }
      search->setText(chinese.left(2));
      QApplication::processEvents();
      save_widget_artifact("issue691_fu2_keyankeitian_english_name", *popup);
      popup->close();
      QApplication::processEvents();
    }
  }
  QFontDatabase::removeApplicationFont(id);
  reset_picker_settings();
}

// The table behind the option: a shown name leads back to exactly one listed family, a name
// another family goes by is not used, search reads both names, and the list is ordered by the
// names shown.
void ui_font_display_names_round_trip_to_the_listed_family() {
  const auto yahei = QStringLiteral("\u5fae\u8f6f\u96c5\u9ed1");
  const auto simsun = QStringLiteral("\u5b8b\u4f53");
  const auto simhei = QStringLiteral("\u9ed1\u4f53");
  const auto yu_medium = QStringLiteral("\u6e38\u30b4\u30b7\u30c3\u30af Medium");
  const QStringList families{QStringLiteral("Arial"), QStringLiteral("Tahoma"), QStringLiteral("Yu Gothic"),
                             simsun, yahei, yu_medium, simhei};
  const QHash<QString, QString> english{
      {QStringLiteral("Arial"), QStringLiteral("Arial")},  // its own name: nothing to show
      {yahei, QStringLiteral("Microsoft YaHei")},
      {simsun, QStringLiteral("SimSun")},
      {yu_medium, QStringLiteral("yu gothic")},             // a listed family already has that name
      {simhei, QStringLiteral("SIMSUN")},                   // another family is already shown as that
  };
  const auto names = patchy::ui::FontDisplayNames::build(
      families, [&english](const QString& family) { return english.value(family); });
  CHECK(!names.empty());
  CHECK(names.display_name(yahei) == QStringLiteral("Microsoft YaHei"));
  CHECK(names.display_name(simsun) == QStringLiteral("SimSun"));
  CHECK(names.display_name(QStringLiteral("Arial")) == QStringLiteral("Arial"));
  CHECK(names.display_name(yu_medium) == yu_medium);
  CHECK(names.display_name(simhei) == simhei);
  CHECK(names.display_name(QStringLiteral("Not Listed")) == QStringLiteral("Not Listed"));

  // Every shown name maps back to the family the database lists, whatever its case.
  for (const auto& family : families) {
    CHECK(names.family_for_display_name(names.display_name(family)) == family);
  }
  CHECK(names.family_for_display_name(QStringLiteral("microsoft  yahei ")) == yahei);
  CHECK(names.family_for_display_name(QStringLiteral("SIMSUN")) == simsun);
  CHECK(names.family_for_display_name(QStringLiteral("Yu Gothic")) == QStringLiteral("Yu Gothic"));
  CHECK(names.family_for_display_name(QStringLiteral("Unknown")) == QStringLiteral("Unknown"));

  CHECK(names.matches_search(yahei, QStringLiteral("yahei")));
  CHECK(names.matches_search(yahei, yahei.left(2)));
  CHECK(!names.matches_search(yahei, QStringLiteral("simsun")));
  CHECK(names.matches_search(QStringLiteral("Tahoma"), QStringLiteral("aho")));
  CHECK(!names.matches_search(simhei, QStringLiteral("simsun")));  // the name it did not get

  CHECK(names.sorted(families) == (QStringList{QStringLiteral("Arial"), yahei, simsun, QStringLiteral("Tahoma"),
                                               QStringLiteral("Yu Gothic"), yu_medium, simhei}));

  // A listed twin of the same face (Qt's Linux database lists a face's second family name as a
  // family of its own when that name's style differs; GitHub issue 691 follow-up 2): the native
  // family folds into the twin, which keeps its row and is found by both names. Without the
  // same-face answer the name stays dropped, as for yu_medium above.
  {
    const auto keyan = QStringLiteral("\u53ef\u76d0\u53ef\u751c\u53ef\u7231\u4f53");
    const QStringList listed{QStringLiteral("AaKYKTKAT"), QStringLiteral("Arial"), keyan, yu_medium};
    const auto lookup = [&](const QString& family) {
      return family == keyan ? QStringLiteral("aakyktkat") : family == yu_medium ? QStringLiteral("Arial") : QString();
    };
    const auto same_face = [&](const QString& family, const QString& other) {
      return family == keyan && other == QStringLiteral("AaKYKTKAT");
    };
    const auto folded = patchy::ui::FontDisplayNames::build(listed, lookup, same_face);
    CHECK(folded.display_name(keyan) == QStringLiteral("AaKYKTKAT"));
    CHECK(folded.row_family(keyan) == QStringLiteral("AaKYKTKAT"));
    CHECK(folded.display_name(yu_medium) == yu_medium);  // another face: dropped
    CHECK(folded.row_family(yu_medium) == yu_medium);
    CHECK(folded.without_twins(listed) == (QStringList{QStringLiteral("AaKYKTKAT"), QStringLiteral("Arial"), yu_medium}));
    CHECK(folded.family_for_display_name(folded.display_name(keyan)) == QStringLiteral("AaKYKTKAT"));
    CHECK(folded.matches_search(QStringLiteral("AaKYKTKAT"), keyan.left(2)));
    CHECK(folded.matches_search(QStringLiteral("AaKYKTKAT"), QStringLiteral("kykt")));
    CHECK(!folded.matches_search(QStringLiteral("Arial"), keyan.left(2)));
    const auto unfolded = patchy::ui::FontDisplayNames::build(listed, lookup);
    CHECK(unfolded.display_name(keyan) == keyan);
    CHECK(unfolded.row_family(keyan) == keyan);
    CHECK(unfolded.without_twins(listed) == listed);
  }

  // Nothing to show: every answer is the family itself and the order is untouched.
  const patchy::ui::FontDisplayNames none;
  CHECK(none.empty());
  CHECK(none.display_name(yahei) == yahei);
  CHECK(none.family_for_display_name(QStringLiteral("Microsoft YaHei")) == QStringLiteral("Microsoft YaHei"));
  CHECK(none.sorted(families) == families);
  CHECK(!none.matches_search(yahei, QStringLiteral("yahei")));
}

// GitHub issue 691 follow-up 2: a family folded into a listed twin of the same face has no row
// of its own; Recent, Favorites and a control set to it show the twin's row, and search by its
// listed name finds the twin.
void ui_font_picker_folds_a_same_face_twin() {
  register_test_fonts(TestFontRole::Verdana);
  reset_picker_settings();
  const EnglishFontNamesOff option_off;
  QWidget host;
  auto* picker = new patchy::ui::FontPickerCombo(&host);
  host.setGeometry(320, 240, 300, 60);
  host.show();
  QApplication::processEvents();
  const auto families = listed_families(*picker);
  if (families.size() < 3) {
    patchy::test::skip("fewer than three font families on this machine");
  }
  // Any two listed families stand in for a face listed under its native and its English name.
  const auto native = families.at(0);
  const auto twin = families.at(1);
  const patchy::ui::ScopedFontDisplayNameLookup lookup(
      [native, twin](const QString& listed) { return listed == native ? twin : QString(); },
      [native, twin](const QString& family, const QString& other) { return family == native && other == twin; });
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QString::fromLatin1(patchy::ui::kFontPickerRecentFamiliesKey), QStringList{native, twin});
    settings.setValue(QString::fromLatin1(patchy::ui::kFontPickerFavoriteFamiliesKey), QStringList{native});
    settings.sync();
  }
  patchy::ui::set_stored_show_font_names_in_english(true);
  picker->setCurrentFont(QFont(native));
  CHECK(picker->currentText() == twin);
  CHECK(picker->currentFont().families().value(0) == native);
  auto* popup = open_picker_popup(*picker);
  CHECK(popup != nullptr);
  auto* list = popup != nullptr ? popup->findChild<QListView*>(QStringLiteral("textFontPickerList")) : nullptr;
  auto* search = popup != nullptr ? popup->findChild<QLineEdit*>(QStringLiteral("textFontPickerSearchEdit")) : nullptr;
  CHECK(list != nullptr && search != nullptr);
  if (list == nullptr || search == nullptr) {
    return;
  }
  const auto all = family_rows(*list, false);
  CHECK(!all.contains(native));
  CHECK(all.count(twin) == 1);
  CHECK(family_rows(*list, true) == QStringList{twin});  // Recent: both entries are one row
  CHECK(list->currentIndex().data(Qt::DisplayRole).toString() == twin);
  for (int row = 0; row < list->model()->rowCount(); ++row) {
    const auto index = list->model()->index(row, 0);
    if (index.data(Qt::DisplayRole).toString() == twin) {
      CHECK(index.data(patchy::ui::kFontPickerFavoriteRole).toBool());
    }
  }
  search->setText(native);  // QTest::keyClicks takes ASCII only
  QApplication::processEvents();
  CHECK(family_rows(*list, false).contains(twin));
  CHECK(!family_rows(*list, false).contains(native));
  popup->close();
  QApplication::processEvents();
  reset_picker_settings();
}

// The picker with the option off and on: off changes nothing; on, the closed control, the row and
// the preview show the English name while currentFont(), Recent and the row's own data keep the
// listed family; search finds the family by either name; an English name typed into the closed
// control picks its family; and toggling refreshes an open control with no restart.
void ui_font_picker_shows_english_names_when_enabled() {
  register_test_fonts(TestFontRole::Verdana);
  reset_picker_settings();
  const EnglishFontNamesOff option_off;
  QWidget host;
  auto* picker = new patchy::ui::FontPickerCombo(&host);
  // Away from the pointer: a popup closed with the pointer over the combo swallows the next open.
  host.setGeometry(320, 240, 300, 60);
  host.show();
  QApplication::processEvents();
  const auto families = listed_families(*picker);
  if (families.size() < 3) {
    patchy::test::skip("fewer than three font families on this machine");
  }
  // Any listed family stands in for one the database names in another script.
  const auto family = families.at(0);
  const auto other = families.at(1);
  const auto english = QStringLiteral("Zz Patchy English 691");
  const patchy::ui::ScopedFontDisplayNameLookup lookup(
      [family, english](const QString& listed) { return listed == family ? english : QString(); });
  const int rows_before = picker->count();
  const auto shown_rows = [](const QListView& list) {
    QStringList out;
    for (int row = 0; row < list.model()->rowCount(); ++row) {
      const auto index = list.model()->index(row, 0);
      if (row_kind(index) == FontPickerRowKind::family) {
        out.append(index.data(patchy::ui::kFontPickerShownNameRole).toString());
      }
    }
    return out;
  };

  // Off (the default): names as the database lists them, and the English name finds nothing.
  CHECK(!patchy::ui::stored_show_font_names_in_english());
  picker->setCurrentFont(QFont(family));
  CHECK(picker->currentText() == family);
  {
    auto* popup = open_picker_popup(*picker);
    CHECK(popup != nullptr);
    auto* list = popup->findChild<QListView*>(QStringLiteral("textFontPickerList"));
    auto* search = popup->findChild<QLineEdit*>(QStringLiteral("textFontPickerSearchEdit"));
    CHECK(list != nullptr && search != nullptr);
    CHECK(family_rows(*list, false) == families);
    CHECK(shown_rows(*list) == families);
    QTest::keyClicks(search, QStringLiteral("patchy english"));
    QApplication::processEvents();
    CHECK(family_rows(*list, false).isEmpty());
    popup->close();
    QApplication::processEvents();
  }

  // On: the open control changes at once; the font it reports does not.
  patchy::ui::set_stored_show_font_names_in_english(true);
  CHECK(picker->currentText() == english);
  CHECK(picker->row_family() == family);
  CHECK(picker->currentFont().families().value(0) == family);
  CHECK(picker->count() == rows_before);
  {
    auto* popup = open_picker_popup(*picker);
    CHECK(popup != nullptr);
    auto* list = popup->findChild<QListView*>(QStringLiteral("textFontPickerList"));
    auto* search = popup->findChild<QLineEdit*>(QStringLiteral("textFontPickerSearchEdit"));
    auto* preview = popup->findChild<patchy::ui::FontPreviewPane*>(QStringLiteral("textFontPickerPreview"));
    CHECK(list != nullptr && search != nullptr && preview != nullptr);
    // Ordered by the shown names; each row still carries the listed family.
    const auto ordered = patchy::ui::font_display_names().sorted(families);
    CHECK(ordered != families);
    CHECK(family_rows(*list, false) == ordered);
    CHECK(shown_rows(*list).count(english) == 1);
    CHECK(!shown_rows(*list).contains(family));
    CHECK(list->currentIndex().data(Qt::DisplayRole).toString() == family);  // opens on the current family
    CHECK(preview->family() == family);
    CHECK(preview->line_texts().contains(english));
    save_widget_artifact("issue691_font_picker_english_name", *popup);

    // Search by the English name, then by the listed one.
    QTest::keyClicks(search, QStringLiteral("PATCHY english"));
    QApplication::processEvents();
    CHECK(family_rows(*list, false) == QStringList{family});
    search->clear();
    QTest::keyClicks(search, family);
    QApplication::processEvents();
    CHECK(family_rows(*list, false).contains(family));
    popup->close();
    QApplication::processEvents();
  }

  // A popup pick of the English row reports and records the listed family.
  picker->setCurrentFont(QFont(other));
  CHECK(picker->currentText() == other);
  {
    auto* popup = open_picker_popup(*picker);
    CHECK(popup != nullptr);
    auto* list = popup->findChild<QListView*>(QStringLiteral("textFontPickerList"));
    auto* search = popup->findChild<QLineEdit*>(QStringLiteral("textFontPickerSearchEdit"));
    CHECK(list != nullptr && search != nullptr);
    QTest::keyClicks(search, english);
    QApplication::processEvents();
    CHECK(list->currentIndex().data(Qt::DisplayRole).toString() == family);
    QTest::keyClick(search, Qt::Key_Return);
    QApplication::processEvents();
  }
  CHECK(picker->currentText() == english);
  CHECK(picker->currentFont().families().value(0) == family);
  CHECK(patchy::ui::stored_recent_font_families() == QStringList{family});

  // The English name typed into the closed control, in any case, picks the same family and adds
  // no row of its own.
  picker->setCurrentFont(QFont(other));
  CHECK(picker->currentFont().families().value(0) == other);
  CHECK(picker->lineEdit() != nullptr);
  picker->lineEdit()->selectAll();
  QTest::keyClicks(picker->lineEdit(), english.toLower());
  QTest::keyClick(picker->lineEdit(), Qt::Key_Return);
  QApplication::processEvents();
  CHECK(picker->count() == rows_before);
  CHECK(picker->currentFont().families().value(0) == family);
  CHECK(picker->row_family() == family);
  CHECK(picker->currentText() == english);

  // A family with no English name is shown as listed.
  picker->setCurrentFont(QFont(other));
  CHECK(picker->currentText() == other);
  CHECK(picker->row_family() == other);

  // Off again: the listed name returns at once.
  picker->setCurrentFont(QFont(family));
  CHECK(picker->currentText() == english);
  patchy::ui::set_stored_show_font_names_in_english(false);
  CHECK(picker->currentText() == family);
  CHECK(picker->currentFont().families().value(0) == family);
  reset_picker_settings();
}

// The Preferences checkbox: off by default, and OK stores ui/showFontNamesInEnglish. Saves a crop
// of the Application page around it for the issue card.
void ui_preferences_show_font_names_in_english_checkbox() {
  ensure_artifact_dir();
  const EnglishFontNamesOff option_off;
  {
    auto settings = patchy::ui::app_settings();
    settings.remove(QString::fromLatin1(patchy::ui::kShowFontNamesInEnglishKey));
  }
  patchy::ui::MainWindow window;
  show_window(window);
  bool saw_dialog = false;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = find_top_level_dialog(QStringLiteral("patchyPreferencesDialog"));
    CHECK(dialog != nullptr);
    if (dialog == nullptr) return;
    auto* check = dialog->findChild<QCheckBox*>(QStringLiteral("preferencesShowFontNamesInEnglishCheck"));
    CHECK(check != nullptr);
    if (check != nullptr) {
      CHECK(!check->isChecked());
      CHECK(check->text() == QStringLiteral("Show font names in English"));
      CHECK(!check->toolTip().isEmpty());
      check->setChecked(true);
      QApplication::processEvents();
      if (auto* group = check->parentWidget(); group != nullptr) {
        const auto whole = capture_widget_artifact("issue691_preferences_application_group", *group);
        const qreal ratio = whole.devicePixelRatio();
        const auto area = check->geometry().adjusted(-8, -54, 8, 54).intersected(group->rect());
        const QRect pixels(qRound(area.x() * ratio), qRound(area.y() * ratio), qRound(area.width() * ratio),
                           qRound(area.height() * ratio));
        if (!whole.isNull()) {
          save_image_artifact("issue691_preferences_show_font_names_in_english", whole.copy(pixels));
        }
      }
    }
    saw_dialog = true;
    dialog->accept();
  }));
  require_action(window, "filePreferencesAction")->trigger();
  QApplication::processEvents();
  CHECK(saw_dialog);
  CHECK(patchy::ui::stored_show_font_names_in_english());
  CHECK(patchy::ui::app_settings().value(QStringLiteral("ui/showFontNamesInEnglish"), false).toBool());
}

// GitHub issue 692: sections a caller hands the picker (the Missing Fonts dialog's "Chosen before"
// and "Suggested") sit above Recent with their notes, leave out families that are not installed
// and sections left empty, and follow the Recent section's rules: hidden while searching and in
// the Favorites view. Their rows pick like any other; a picker with no sections is unchanged.
void ui_font_picker_extra_sections_sit_above_recent_and_follow_its_rules() {
  register_test_fonts(TestFontRole::Verdana);
  reset_picker_settings();
  patchy::ui::MainWindow window;
  show_window(window);
  auto* picker = type_tool_picker(window);
  CHECK(picker != nullptr);
  const auto families = listed_families(*picker);
  if (families.size() < 3) {
    patchy::test::skip("fewer than three font families on this machine");
  }
  const auto first = families.at(0);
  const auto second = families.at(1);
  const auto third = families.at(2);
  const auto missing = QStringLiteral("Patchy Missing Section Font 692");
  const auto reason = QStringLiteral("same character widths");
  patchy::ui::record_recent_font_family(second);
  CHECK(picker->extra_sections().empty());
  picker->set_extra_sections({
      {QStringLiteral("Chosen before"), {{second, QString()}, {missing, QString()}, {second, QStringLiteral("twice")}}},
      {QStringLiteral("Nothing installed"), {{missing, QStringLiteral("never shown")}}},
      {QStringLiteral("Suggested"), {{first, reason}, {third, QString()}}},
  });
  {
    const QSignalBlocker blocker(picker);
    picker->setCurrentFont(QFont(third));
  }

  auto* popup = open_picker_popup(*picker);
  CHECK(popup != nullptr);
  auto* search = popup->findChild<QLineEdit*>(QStringLiteral("textFontPickerSearchEdit"));
  auto* list = popup->findChild<QListView*>(QStringLiteral("textFontPickerList"));
  auto* favorites = popup->findChild<QToolButton*>(QStringLiteral("textFontPickerFavoritesButton"));
  CHECK(search != nullptr && list != nullptr && favorites != nullptr);
  auto* model = list->model();
  const auto text_at = [model](int row) { return model->index(row, 0).data(Qt::DisplayRole).toString(); };
  const auto section_at = [model](int row) {
    return model->index(row, 0).data(patchy::ui::kFontPickerExtraSectionRole).toInt();
  };
  const auto note_at = [model](int row) {
    return model->index(row, 0).data(patchy::ui::kFontPickerRowNoteRole).toString();
  };
  const auto extra_rows = [model, &section_at] {
    int rows = 0;
    for (int row = 0; row < model->rowCount(); ++row) {
      rows += section_at(row) >= 0 || row_kind(model->index(row, 0)) == FontPickerRowKind::extra_section_header ? 1 : 0;
    }
    return rows;
  };
  // Chosen before (the installed family once), Suggested, Recent, All Fonts, then every family.
  CHECK(model->rowCount() > 8);
  CHECK(row_kind(model->index(0, 0)) == FontPickerRowKind::extra_section_header);
  CHECK(text_at(0) == QStringLiteral("Chosen before"));
  CHECK(text_at(1) == second && section_at(1) == 0 && note_at(1).isEmpty());
  CHECK(row_kind(model->index(2, 0)) == FontPickerRowKind::extra_section_header);
  CHECK(text_at(2) == QStringLiteral("Suggested"));  // the section with nothing installed has no header
  CHECK(text_at(3) == first && section_at(3) == 2 && note_at(3) == reason);
  CHECK(text_at(4) == third && section_at(4) == 2 && note_at(4).isEmpty());
  CHECK(row_kind(model->index(5, 0)) == FontPickerRowKind::recent_header);
  CHECK(text_at(6) == second && section_at(6) == -1);
  CHECK(model->index(6, 0).data(patchy::ui::kFontPickerRecentRowRole).toBool());
  CHECK(row_kind(model->index(7, 0)) == FontPickerRowKind::all_header);
  CHECK(section_at(0) == -1 && section_at(8) == -1);
  CHECK(extra_rows() == 5);
  for (const int header : {0, 2}) {
    CHECK((model->flags(model->index(header, 0)) & Qt::ItemIsSelectable) == 0);
  }
  CHECK(row_kind(model->index(3, 0)) == FontPickerRowKind::family);
  CHECK((model->flags(model->index(3, 0)) & Qt::ItemIsSelectable) != 0);
  // Opens on the current family's topmost row, with the sections in view: they sit in the pane
  // above the divider with Recent, and the full list starts at All Fonts.
  CHECK(list->currentIndex().row() == 4);
  auto* pinned = pinned_list(*popup);
  CHECK(pinned != nullptr && pinned->isVisible());
  CHECK(pinned->model()->rowCount() == 7);
  CHECK(pinned->verticalScrollBar()->value() == 0);
  CHECK(pinned->currentIndex().row() == 4);
  CHECK(row_in_view(*pinned, 0) && row_in_view(*pinned, 4));
  CHECK(list->isRowHidden(6) && !list->isRowHidden(7));
  hover_list(*pinned, pinned->visualRect(pinned->model()->index(3, 0)).center());
  save_widget_artifact("issue692_font_picker_extra_sections", *popup);

  // The arrow keys step over every header.
  QTest::keyClick(search, Qt::Key_Up);
  CHECK(list->currentIndex().row() == 3);
  QTest::keyClick(search, Qt::Key_Up);
  CHECK(list->currentIndex().row() == 1);
  QTest::keyClick(search, Qt::Key_Up);
  CHECK(list->currentIndex().row() == 1);
  QTest::keyClick(search, Qt::Key_Down);
  QTest::keyClick(search, Qt::Key_Down);
  QTest::keyClick(search, Qt::Key_Down);
  CHECK(list->currentIndex().row() == 6);
  QTest::keyClick(search, Qt::Key_Down);
  CHECK(list->currentIndex().row() == 8);

  // Searching hides the sections like Recent; an empty box brings them back.
  QTest::keyClicks(search, first.left(2));
  QApplication::processEvents();
  CHECK(header_rows(*list) == 0);
  CHECK(extra_rows() == 0);
  CHECK(!pinned->isVisible());
  search->clear();
  QApplication::processEvents();
  CHECK(header_rows(*list) == 4);
  CHECK(extra_rows() == 5);
  CHECK(pinned->isVisible() && pinned->model()->rowCount() == 7);

  // The Favorites view replaces them too.
  favorites->click();
  QApplication::processEvents();
  CHECK(row_kind(model->index(0, 0)) == FontPickerRowKind::favorites_header);
  CHECK(extra_rows() == 0);
  favorites->click();
  QApplication::processEvents();
  CHECK(extra_rows() == 5);

  // A click on a section row picks the font and closes the popup.
  CHECK(text_at(3) == first);
  const auto row_rect = pinned->visualRect(pinned->model()->index(3, 0));
  const QPoint name_point(row_rect.left() + 12, row_rect.center().y());
  hover_list(*pinned, name_point);
  QTest::mouseClick(pinned->viewport(), Qt::LeftButton, Qt::NoModifier, name_point);
  QApplication::processEvents();
  CHECK(picker->currentText() == first);
  CHECK(!popup_visible());

  // No sections: the list is the plain one again (Recent, All Fonts and the families).
  picker->set_extra_sections({});
  QTest::qWait(350);  // past the reopen guard of a popup that just closed
  auto* plain = open_picker_popup(*picker);
  CHECK(plain != nullptr);
  if (plain != nullptr) {
    auto* plain_list = plain->findChild<QListView*>(QStringLiteral("textFontPickerList"));
    CHECK(plain_list != nullptr);
    if (plain_list != nullptr) {
      CHECK(row_kind(plain_list->model()->index(0, 0)) == FontPickerRowKind::recent_header);
      CHECK(header_rows(*plain_list) == 2);
      for (int row = 0; row < plain_list->model()->rowCount(); ++row) {
        CHECK(plain_list->model()->index(row, 0).data(patchy::ui::kFontPickerExtraSectionRole).toInt() == -1);
      }
    }
    plain->close();
    QApplication::processEvents();
  }
  reset_picker_settings();
}

// A face that claims Latin and still states the Symbol class (GitHub issue 691 follow-up, URW's
// Standard Symbols PS and D050000L on Linux): the bundled Liberation Sans, renamed and with its
// OS/2 sFamilyClass set to 12 (Symbolic) in memory. Its letters stay letters, which is enough:
// the picker goes by the class. The family name, or empty when the font could not be made.
QString register_latin_claiming_symbol_font() {
  QFile file(QStringLiteral(PATCHY_SOURCE_DIR "/third_party/fonts-web/liberation/LiberationSans-Regular.ttf"));
  if (!file.open(QIODevice::ReadOnly)) {
    return {};
  }
  auto bytes = file.readAll();
  const auto u16 = [&bytes](qsizetype at) {
    return static_cast<quint16>((static_cast<quint8>(bytes[at]) << 8) | static_cast<quint8>(bytes[at + 1]));
  };
  const auto u32 = [&u16](qsizetype at) { return (static_cast<quint32>(u16(at)) << 16) | u16(at + 2); };
  bool patched = false;
  for (int table = 0; table < u16(4); ++table) {
    const qsizetype record = 12 + 16 * table;
    if (bytes.mid(record, 4) == QByteArrayLiteral("OS/2")) {
      const auto os2 = static_cast<qsizetype>(u32(record + 8));
      bytes[os2 + 30] = 12;  // sFamilyClass: Symbolic
      bytes[os2 + 31] = 3;
      patched = true;
    }
  }
  if (!patched) {
    return {};
  }
  // Same-length names, so no offset moves: the UTF-16 (Windows) and the Latin-1 (Macintosh)
  // records alike.
  const auto utf16 = [](const char* text) {
    QByteArray out;
    for (const char* ch = text; *ch != '\0'; ++ch) {
      out.append('\0');
      out.append(*ch);
    }
    return out;
  };
  for (const auto& [from, to] : {std::pair{"Liberation Sans", "Patchy Symbolic"}, std::pair{"LiberationSans", "PatchySymbolic"}}) {
    bytes.replace(utf16(from), utf16(to));
    bytes.replace(QByteArray(from), QByteArray(to));
  }
  const int id = QFontDatabase::addApplicationFontFromData(bytes);
  return id < 0 ? QString() : QFontDatabase::applicationFontFamilies(id).value(0);
}

// GitHub issue 691 follow-up: a Symbol-class family draws its name in the UI font with a glyph
// sample beside it, also when it claims Latin; text families keep their own face and Wingdings
// (no Latin) is unchanged. URW's own fonts are checked too where this machine has them
// (installed on Linux, or in local-test-fixtures/fonts/urw-base35).
void ui_font_picker_symbol_faces_show_a_readable_name() {
  reset_picker_settings();
  register_test_fonts(TestFontRole::Wingdings);
  (void)QFontDatabase::addApplicationFont(
      QStringLiteral(PATCHY_SOURCE_DIR "/third_party/fonts-web/carlito/Carlito-Regular.ttf"));
  const auto urw_dir = patchy::test::local_fixtures_root() / "fonts" / "urw-base35";
  for (const auto* file : {"StandardSymbolsPS.otf", "D050000L.otf"}) {
    if (const auto path = urw_dir / file; std::filesystem::exists(path)) {
      (void)QFontDatabase::addApplicationFont(patchy::ui::to_qstring(path));
    }
  }
  const auto symbolic = register_latin_claiming_symbol_font();
  CHECK(!symbolic.isEmpty());
  if (symbolic.isEmpty()) {
    return;
  }
  const auto installed = patchy::ui::font_families_without_foundries(QFontDatabase::families());
  QStringList urw;
  for (const auto& name : {QStringLiteral("Standard Symbols PS"), QStringLiteral("D050000L")}) {
    if (installed.contains(name)) {
      urw.append(name);
    }
  }
  const bool has_wingdings = installed.contains(QStringLiteral("Wingdings"));
  QStringList recent{symbolic};
  recent.append(urw);
  if (has_wingdings) {
    recent.append(QStringLiteral("Wingdings"));
  }
  recent.append(QStringLiteral("Carlito"));
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QString::fromLatin1(patchy::ui::kFontPickerRecentFamiliesKey), recent);
    settings.sync();
  }
  patchy::ui::MainWindow window;
  show_window(window);
  auto* picker = type_tool_picker(window);
  CHECK(picker != nullptr);
  if (picker == nullptr) {
    return;
  }

  // The popup first, so the capture shows what a user sees before any check can stop the test.
  auto* popup = open_picker_popup(*picker);
  CHECK(popup != nullptr);
  if (popup != nullptr) {
    auto* list = popup->findChild<QListView*>(QStringLiteral("textFontPickerList"));
    CHECK(list != nullptr);
    if (list != nullptr) {
      CHECK(family_rows(*list, true) == recent);
      // The Recent section in view, the preview on a symbol face (URW's own where installed).
      list->scrollToTop();
      const auto shown = urw.isEmpty() ? symbolic : urw.front();
      for (int row = 0; row < list->model()->rowCount(); ++row) {
        const auto index = list->model()->index(row, 0);
        if (index.data(patchy::ui::kFontPickerRecentRowRole).toBool() && index.data(Qt::DisplayRole).toString() == shown) {
          list->setCurrentIndex(index);
          break;
        }
      }
      QApplication::processEvents();
    }
    QTest::qWait(50);
    save_widget_artifact("font_picker_symbol_rows", *popup);
    popup->close();
    QApplication::processEvents();
  }

  for (const auto& family : QStringList{symbolic} + urw) {
    const auto info = picker->family_render_info(family);
    CHECK(info.latin_capable);
    CHECK(info.symbol_glyphs);
    CHECK(info.display_font.family() != family);  // the name in the UI font
    CHECK(!info.row_sample.isEmpty());
    CHECK(info.row_sample.size() <= 9);
    // The preview: the name in the UI font first, then the glyphs under Symbol, no pangram.
    patchy::ui::FontPreviewPane pane(*picker, nullptr);
    pane.set_family(family);
    const auto lines = pane.line_texts();
    CHECK(lines.size() >= 2);
    CHECK(lines.value(0) == family);
    for (const auto& line : lines) {
      CHECK(!line.contains(QStringLiteral("quick brown fox")));
    }
  }
  const auto text_face = picker->family_render_info(QStringLiteral("Carlito"));
  CHECK(text_face.latin_capable);
  CHECK(!text_face.symbol_glyphs);
  CHECK(text_face.display_font.family() == QStringLiteral("Carlito"));
  CHECK(text_face.row_sample.isEmpty());
  if (has_wingdings) {
    const auto wingdings = picker->family_render_info(QStringLiteral("Wingdings"));
    CHECK(!wingdings.latin_capable);
    CHECK(!wingdings.symbol_glyphs);
    CHECK(wingdings.display_font.family() != QStringLiteral("Wingdings"));
    CHECK(!wingdings.row_sample.isEmpty());
  }
  reset_picker_settings();
}

// A popup with enough families that the current one sits far down the full list.
// Every face of each family: a role that registers part of an installed family (TimesNewRoman's
// Regular and Bold) leaves the process listing only those faces, and later tests lose the others.
void register_many_test_fonts() {
  for (const auto role : {TestFontRole::UiDefault, TestFontRole::CenturyGothic, TestFontRole::Verdana,
                          TestFontRole::ArialBlack, TestFontRole::Candara, TestFontRole::Georgia,
                          TestFontRole::BookmanOldStyle, TestFontRole::TimesNewRomanFaces, TestFontRole::CourierNew,
                          TestFontRole::FranklinGothicMedium, TestFontRole::ScriptFeatures}) {
    register_test_fonts(role);
  }
}

// Recent stays in view (Seth, December 2026): the popup opened scrolled to the current font in
// the full list, with the Recent section out of sight above it. Recent now has its own pane above
// a divider; the full list under it still opens on the current font. The pane goes while a search
// or the Favorites view replaces the sections, and the keyboard crosses the divider.
void ui_font_picker_recent_pane_stays_in_view() {
  register_many_test_fonts();
  reset_picker_settings();
  patchy::ui::MainWindow window;
  show_window(window);
  auto* picker = type_tool_picker(window);
  CHECK(picker != nullptr);
  const auto families = listed_families(*picker);
  std::cout << "  note: " << families.size() << " families listed\n";
  if (families.size() < 16) {
    patchy::test::skip("fewer than sixteen font families on this machine");
  }
  const QStringList recent{families.at(2), families.at(7), families.at(4)};
  const auto current = families.at(families.size() - 3);
  {
    auto settings = patchy::ui::app_settings();
    settings.remove(QStringLiteral("ui/textFontPickerPopupSize"));
    settings.setValue(QString::fromLatin1(patchy::ui::kFontPickerRecentFamiliesKey), recent);
  }
  {
    const QSignalBlocker blocker(picker);
    picker->setCurrentFont(QFont(current));
  }
  auto* popup = open_picker_popup(*picker);
  CHECK(popup != nullptr);
  auto* search = popup->findChild<QLineEdit*>(QStringLiteral("textFontPickerSearchEdit"));
  auto* list = popup->findChild<QListView*>(QStringLiteral("textFontPickerList"));
  auto* pinned = pinned_list(*popup);
  auto* splitter = popup->findChild<QSplitter*>(QStringLiteral("textFontPickerSplitter"));
  auto* style = popup->findChild<QComboBox*>(QStringLiteral("textFontPickerStyleCombo"));
  auto* favorites = popup->findChild<QToolButton*>(QStringLiteral("textFontPickerFavoritesButton"));
  CHECK(search != nullptr && list != nullptr && pinned != nullptr && splitter != nullptr && style != nullptr &&
        favorites != nullptr);
  auto* model = list->model();

  // The pane: the Recent header and its three fonts, all in view, above the divider.
  CHECK(pinned->isVisible());
  CHECK(pinned->model()->rowCount() == 4);
  CHECK(row_kind(pinned->model()->index(0, 0)) == FontPickerRowKind::recent_header);
  for (int row = 0; row < 4; ++row) {
    CHECK(row_in_view(*pinned, row));
    CHECK(list->isRowHidden(row));
  }
  CHECK(pinned->model()->index(1, 0).data(Qt::DisplayRole).toString() == recent.at(0));
  CHECK(pinned->model()->index(3, 0).data(Qt::DisplayRole).toString() == recent.at(2));
  CHECK(pinned->model()->index(1, 0).data(patchy::ui::kFontPickerRowRemovableRole).toBool());
  CHECK(pinned->verticalScrollBar()->maximum() == 0);  // no taller than its rows need, and no shorter
  CHECK(pinned->geometry().bottom() < list->geometry().top());
  CHECK(splitter->handle(1)->isVisible());
  // The full list: scrolled to the current font, its row selected and in view, the Recent rows
  // nowhere in it.
  const int current_row = family_row(*list, current, false);
  CHECK(current_row > 4);
  CHECK(list->currentIndex().row() == current_row);
  CHECK(row_in_view(*list, current_row));
  CHECK(list->verticalScrollBar()->value() > 0);
  CHECK(!pinned->currentIndex().isValid());
  CHECK(row_kind(model->index(4, 0)) == FontPickerRowKind::all_header);
  QTest::qWait(50);
  save_widget_artifact("local084_font_menu", *popup);

  // Tab moves the current row into the pane; Down walks it and crosses the divider into the full
  // list; Up comes back; Tab from the pane returns to the font the full list was on.
  QTest::keyClick(search, Qt::Key_Tab);
  CHECK(list->currentIndex().row() == 1);
  CHECK(pinned->currentIndex().row() == 1);
  QTest::keyClick(search, Qt::Key_Down);
  QTest::keyClick(search, Qt::Key_Down);
  CHECK(list->currentIndex().row() == 3);
  QTest::keyClick(search, Qt::Key_Down);
  CHECK(list->currentIndex().row() == 5);  // the first font of the full list, past the All Fonts header
  CHECK(!pinned->currentIndex().isValid());
  CHECK(row_in_view(*list, 5) && row_in_view(*list, 4));
  QTest::keyClick(search, Qt::Key_Up);
  CHECK(list->currentIndex().row() == 3);
  CHECK(pinned->currentIndex().row() == 3);
  QTest::keyClick(search, Qt::Key_Tab);
  CHECK(list->currentIndex().row() == current_row);
  CHECK(row_in_view(*list, current_row));
  QTest::keyClick(search, Qt::Key_Backtab);
  CHECK(list->currentIndex().row() == 1);
  // Page Down from the pane never rests on a header and ends in the full list.
  QTest::keyClick(search, Qt::Key_PageDown);
  CHECK(row_kind(list->currentIndex()) == FontPickerRowKind::family);
  CHECK(list->currentIndex().row() > 1);

  // A filter reaches the pane like the list: only the recent fonts that pass stay, and the pane
  // shrinks to them.
  const int pane_height = pinned->height();
  int recent_mono = 0;
  for (const auto& family : recent) {
    recent_mono += QFontDatabase::isFixedPitch(family) ? 1 : 0;
  }
  style->setCurrentIndex(style->findData(QStringLiteral("monospace")));
  QApplication::processEvents();
  CHECK(family_rows(*list, true).size() == recent_mono);
  CHECK(pinned->isVisible() == (recent_mono > 0));
  if (recent_mono > 0 && recent_mono < recent.size()) {
    CHECK(pinned->height() < pane_height);
  }
  style->setCurrentIndex(0);
  QApplication::processEvents();
  CHECK(pinned->isVisible() && pinned->height() == pane_height);

  // A search replaces the sections with its matches: the pane and the divider go, and come back.
  QTest::keyClicks(search, current.left(3));
  QApplication::processEvents();
  CHECK(!pinned->isVisible() && !splitter->handle(1)->isVisible());
  CHECK(header_rows(*list) == 0);
  CHECK(family_rows(*list, false).contains(current));
  CHECK(!list->isRowHidden(0));
  search->clear();
  QApplication::processEvents();
  CHECK(pinned->isVisible() && pinned->height() == pane_height);
  CHECK(list->isRowHidden(0) && list->isRowHidden(3) && !list->isRowHidden(4));
  // So does the Favorites view.
  favorites->click();
  QApplication::processEvents();
  CHECK(!pinned->isVisible());
  CHECK(row_kind(model->index(0, 0)) == FontPickerRowKind::favorites_header && !list->isRowHidden(0));
  favorites->click();
  QApplication::processEvents();
  CHECK(pinned->isVisible() && pinned->height() == pane_height);

  // The star on a pane row toggles the favorite there and on the font's row in the full list.
  click_row_button(*list, 2, FontPickerRowButton::favorite);
  CHECK(popup->isVisible());
  CHECK(pinned->model()->index(2, 0).data(patchy::ui::kFontPickerFavoriteRole).toBool());
  CHECK(model->index(family_row(*list, recent.at(1), false), 0).data(patchy::ui::kFontPickerFavoriteRole).toBool());
  click_row_button(*list, 2, FontPickerRowButton::favorite);
  CHECK(patchy::ui::stored_favorite_font_families().isEmpty());

  // Hovering a pane row previews it; a click on it picks the font and closes the popup.
  auto* preview = popup->findChild<patchy::ui::FontPreviewPane*>(QStringLiteral("textFontPickerPreview"));
  const auto row_rect = pinned->visualRect(pinned->model()->index(2, 0));
  const QPoint name_point(row_rect.left() + 12, row_rect.center().y());
  hover_list(*pinned, name_point);
  CHECK(preview != nullptr && preview->family() == recent.at(1));
  QTest::mouseClick(pinned->viewport(), Qt::LeftButton, Qt::NoModifier, name_point);
  QApplication::processEvents();
  CHECK(picker->currentText() == recent.at(1));
  CHECK(!popup_visible());
  CHECK(patchy::ui::stored_recent_font_families().value(0) == recent.at(1));
  reset_picker_settings();
}

struct PaneDrag {
  int start{0};
  int after_burst{0};
  int after_release{0};
  int coalesced{0};
  int stored{0};
  int content{0};
};

// The divider drags to show more or fewer recent fonts, never more than there are, and the height
// persists in ui/textFontPickerRecentPaneHeight. Its moves coalesce like any drag that does more
// than move an overlay (docs/interactive-previews-drag-coalescing.md): queued moves end where the
// same moves sent one by one do.
void ui_font_picker_recent_pane_divider_drags_and_persists() {
  register_many_test_fonts();
  reset_picker_settings();
  patchy::ui::MainWindow window;
  show_window(window);
  auto* picker = type_tool_picker(window);
  CHECK(picker != nullptr);
  const auto families = listed_families(*picker);
  if (families.size() < 16) {
    patchy::test::skip("fewer than sixteen font families on this machine");
  }
  QStringList recent;
  for (int n = 0; n < patchy::ui::kMaxRecentFontFamilies; ++n) {
    recent.append(families.at(n + 1));
  }
  {
    const QSignalBlocker blocker(picker);
    picker->setCurrentFont(QFont(families.at(families.size() - 2)));
  }
  const auto height_key = QString::fromLatin1(patchy::ui::kFontPickerRecentPaneHeightKey);
  const auto run = [&](bool queued) {
    PaneDrag result;
    {
      auto settings = patchy::ui::app_settings();
      settings.remove(QStringLiteral("ui/textFontPickerPopupSize"));
      settings.remove(height_key);
      settings.setValue(QString::fromLatin1(patchy::ui::kFontPickerRecentFamiliesKey), recent);
    }
    auto* popup = open_picker_popup(*picker);
    CHECK(popup != nullptr);
    auto* pinned = pinned_list(*popup);
    auto* list = popup->findChild<QListView*>(QStringLiteral("textFontPickerList"));
    auto* splitter = popup->findChild<QSplitter*>(QStringLiteral("textFontPickerSplitter"));
    CHECK(pinned != nullptr && list != nullptr && splitter != nullptr);
    auto* handle = splitter->handle(1);
    CHECK(handle->isVisible());
    // Eight recent fonts and their header: more than the pane shows at first (five rows at most),
    // so the pane scrolls and the divider has somewhere to go.
    CHECK(pinned->model()->rowCount() == 9);
    const int row = pinned->visualRect(pinned->model()->index(0, 0)).height();
    result.start = pinned->height();
    result.content = pinned->maximumHeight();
    CHECK(row > 0 && result.start < result.content);
    CHECK(pinned->viewport()->height() <= 5 * row);
    CHECK(pinned->viewport()->height() % row == 0);  // whole rows
    CHECK(pinned->verticalScrollBar()->maximum() > 0);
    CHECK(!patchy::ui::app_settings().contains(height_key));  // nothing stored until the user drags

    const auto deliver = [handle](QPoint position) {
      QMouseEvent event(QEvent::MouseMove, QPointF(position), QPointF(handle->mapToGlobal(position)), Qt::NoButton,
                        Qt::LeftButton, Qt::NoModifier);
      QApplication::sendEvent(handle, &event);
    };
    const QPoint from(handle->width() / 2, handle->height() / 2);
    patchy::ui::set_slider_drag_coalescing_all_moves_for_testing(queued);
    const auto restore = qScopeGuard([] { patchy::ui::set_slider_drag_coalescing_all_moves_for_testing(false); });
    send_mouse(*handle, QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
    const int before = patchy::ui::slider_drag_moves_coalesced_for_testing();
    // The handle moves under the pointer, so every position is where the pointer is on screen.
    const auto origin = handle->mapToGlobal(from);
    const auto move_to = [&](int dy) { deliver(handle->mapFromGlobal(origin + QPoint(0, dy))); };
    for (int step = 1; step <= 30; ++step) {
      move_to(step);
    }
    process_events_for(50);
    result.after_burst = pinned->height();
    move_to(40);  // applied, opens a pass
    move_to(row + row / 2);  // recorded when queued
    result.coalesced = patchy::ui::slider_drag_moves_coalesced_for_testing() - before;
    send_mouse(*handle, QEvent::MouseButtonRelease, handle->mapFromGlobal(origin + QPoint(0, row + row / 2)),
               Qt::LeftButton, Qt::NoButton);
    process_events_for(20);
    result.after_release = pinned->height();
    result.stored = patchy::ui::app_settings().value(height_key).toInt();
    if (!queued) {
      save_widget_artifact("local084_font_menu_dragged", *popup);
    }
    popup->close();
    QApplication::processEvents();
    QTest::qWait(350);  // past the reopen guard of a popup that just closed
    return result;
  };
  const auto sent = run(false);
  const auto queued = run(true);
  std::cout << "  note: pane " << sent.start << " px, " << sent.after_burst << "/" << queued.after_burst
            << " after the burst sent/queued, " << sent.after_release << "/" << queued.after_release
            << " after the release, " << queued.coalesced << " moves coalesced, " << sent.content << " px of rows\n";
  const int row_and_a_half = sent.after_release - sent.start;
  CHECK(sent.after_burst == sent.start + 30);
  CHECK(row_and_a_half > 30);
  CHECK(sent.stored == sent.after_release);
  CHECK(sent.coalesced == 0);
  CHECK(queued.coalesced == 30);  // 29 of the burst, then the move behind the one that opened a pass
  CHECK(queued.after_burst == sent.after_burst);
  CHECK(queued.after_release == sent.after_release);
  CHECK(queued.stored == sent.stored);

  // The next popup opens with the stored height; the full list takes the rest.
  auto* popup = open_picker_popup(*picker);
  CHECK(popup != nullptr);
  auto* pinned = pinned_list(*popup);
  auto* list = popup->findChild<QListView*>(QStringLiteral("textFontPickerList"));
  auto* splitter = popup->findChild<QSplitter*>(QStringLiteral("textFontPickerSplitter"));
  CHECK(pinned != nullptr && list != nullptr && splitter != nullptr);
  CHECK(pinned->height() == sent.stored);
  CHECK(row_in_view(*list, list->currentIndex().row()));  // still on the current font
  // Resizing the popup leaves the pane as the user set it.
  popup->resize(popup->width(), popup->height() + 60);
  QApplication::processEvents();
  CHECK(pinned->height() == sent.stored);

  // The divider stops at the pane's rows (no blank space under the last recent font) and above
  // the full list's least height.
  auto* handle = splitter->handle(1);
  const auto drag_to = [handle](int dy) {
    const QPoint from(handle->width() / 2, handle->height() / 2);
    const auto target = handle->mapToGlobal(from) + QPoint(0, dy);
    send_mouse(*handle, QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
    QMouseEvent event(QEvent::MouseMove, QPointF(handle->mapFromGlobal(target)), QPointF(target), Qt::NoButton,
                      Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(handle, &event);
    send_mouse(*handle, QEvent::MouseButtonRelease, handle->mapFromGlobal(target), Qt::LeftButton, Qt::NoButton);
    QApplication::processEvents();
  };
  popup->resize(popup->width(), 900);
  QApplication::processEvents();
  drag_to(2000);
  CHECK(pinned->height() == sent.content);
  CHECK(pinned->verticalScrollBar()->maximum() == 0);
  CHECK(row_in_view(*pinned, 8));
  CHECK(patchy::ui::app_settings().value(height_key).toInt() == sent.content);
  drag_to(-4000);
  const int row = pinned->visualRect(pinned->model()->index(0, 0)).height();
  CHECK(pinned->height() == pinned->minimumHeight());
  CHECK(pinned->viewport()->height() == 2 * row);  // the header and one font always stay
  CHECK(list->height() >= list->minimumHeight());
  popup->close();
  QApplication::processEvents();
  {
    auto settings = patchy::ui::app_settings();
    settings.remove(QStringLiteral("ui/textFontPickerPopupSize"));
  }
  reset_picker_settings();
}

// Sort by Language (GitHub issue 865 follow-up): each family's one section, from the writing
// systems Qt lists, and the user's own writing systems from the UI language and the locale.
void ui_font_language_groups_pick_one_section_per_family() {
  using WS = QFontDatabase::WritingSystem;
  using QFD = QFontDatabase;
  CHECK(patchy::ui::own_writing_systems(QStringLiteral("ja"), QLocale(QStringLiteral("en_US"))) ==
        (std::vector<WS>{QFD::Japanese}));
  CHECK(patchy::ui::own_writing_systems(QStringLiteral("en"), QLocale(QStringLiteral("ja_JP"))) ==
        (std::vector<WS>{QFD::Japanese}));
  CHECK(patchy::ui::own_writing_systems(QStringLiteral("en"), QLocale(QStringLiteral("en_US"))) ==
        (std::vector<WS>{QFD::Latin}));
  CHECK(patchy::ui::own_writing_systems(QStringLiteral("ja"), QLocale(QStringLiteral("zh_CN"))) ==
        (std::vector<WS>{QFD::Japanese, QFD::SimplifiedChinese}));
  CHECK(patchy::ui::own_writing_systems(QStringLiteral("zh_TW"), QLocale(QStringLiteral("zh_TW"))) ==
        (std::vector<WS>{QFD::TraditionalChinese}));
  CHECK(patchy::ui::own_writing_systems(QStringLiteral("ru"), QLocale(QStringLiteral("de_DE"))) ==
        (std::vector<WS>{QFD::Cyrillic}));
  CHECK(patchy::ui::own_writing_systems(QStringLiteral("en"), QLocale(QStringLiteral("vi_VN"))) ==
        (std::vector<WS>{QFD::Vietnamese}));
  CHECK(patchy::ui::own_writing_systems(QStringLiteral("ko"), QLocale::c()) == (std::vector<WS>{QFD::Korean}));

  // Families as Windows lists them (writing systems only; nothing is loaded).
  const QHash<QString, QList<WS>> systems{
      {QStringLiteral("Wide Latin"),
       {QFD::Latin, QFD::Greek, QFD::Cyrillic, QFD::Vietnamese, QFD::Hebrew, QFD::Arabic}},  // Arial
      {QStringLiteral("Plain Latin"), {QFD::Latin}},
      {QStringLiteral("Gothic JP"), {QFD::Latin, QFD::Greek, QFD::Cyrillic, QFD::Japanese}},
      {QStringLiteral("Hei SC"), {QFD::Latin, QFD::SimplifiedChinese, QFD::TraditionalChinese}},
      {QStringLiteral("Ming TC"), {QFD::Latin, QFD::TraditionalChinese}},
      {QStringLiteral("Pan CJK"),
       {QFD::Latin, QFD::Japanese, QFD::Korean, QFD::SimplifiedChinese, QFD::TraditionalChinese}},
      {QStringLiteral("Hebrew Text"), {QFD::Latin, QFD::Hebrew}},  // David
      {QStringLiteral("Liberation-like"), {QFD::Latin, QFD::Greek, QFD::Cyrillic, QFD::Hebrew}},
      {QStringLiteral("Greek Only"), {QFD::Greek}},
      {QStringLiteral("Dingbats"), {QFD::Symbol}},
  };
  const auto systems_of = [&systems](const QString& family) { return systems.value(family); };
  const QStringList families = systems.keys();

  // English UI, US locale: Latin is the own section and comes first; CJK fonts keep their own
  // sections; a wide font that also claims Hebrew and Arabic stays Latin; Symbol is last.
  {
    const std::vector<WS> own{QFD::Latin};
    const auto groups = patchy::ui::group_families_by_language(families, own, systems_of);
    CHECK(groups.primary.size() == families.size());  // every family in exactly one section
    CHECK(groups.primary.value(QStringLiteral("Wide Latin")) == QFD::Latin);
    CHECK(groups.primary.value(QStringLiteral("Plain Latin")) == QFD::Latin);
    CHECK(groups.primary.value(QStringLiteral("Gothic JP")) == QFD::Japanese);
    CHECK(groups.primary.value(QStringLiteral("Hei SC")) == QFD::SimplifiedChinese);
    CHECK(groups.primary.value(QStringLiteral("Ming TC")) == QFD::TraditionalChinese);
    CHECK(groups.primary.value(QStringLiteral("Pan CJK")) == QFD::Japanese);
    CHECK(groups.primary.value(QStringLiteral("Hebrew Text")) == QFD::Hebrew);
    CHECK(groups.primary.value(QStringLiteral("Liberation-like")) == QFD::Latin);
    CHECK(groups.primary.value(QStringLiteral("Greek Only")) == QFD::Greek);
    CHECK(groups.primary.value(QStringLiteral("Dingbats")) == QFD::Symbol);
    CHECK(!groups.order.empty() && groups.order.front() == QFD::Latin && groups.order.back() == QFD::Symbol);
    CHECK(groups.order.size() == 7);  // Latin, Japanese, the two Chinese, Hebrew, Greek, Symbol: no empty section
    // The rest by translated name, as the Language combo sorts.
    QCollator collator;
    collator.setCaseSensitivity(Qt::CaseInsensitive);
    for (std::size_t i = 2; i + 1 < groups.order.size(); ++i) {
      CHECK(collator.compare(QFontDatabase::writingSystemName(groups.order[i - 1]),
                             QFontDatabase::writingSystemName(groups.order[i])) <= 0);
    }
  }
  // Traditional Chinese UI: every family that covers it is listed there, first.
  {
    const std::vector<WS> own{QFD::TraditionalChinese};
    const auto groups = patchy::ui::group_families_by_language(families, own, systems_of);
    CHECK(groups.order.front() == QFD::TraditionalChinese);
    CHECK(groups.primary.value(QStringLiteral("Hei SC")) == QFD::TraditionalChinese);
    CHECK(groups.primary.value(QStringLiteral("Pan CJK")) == QFD::TraditionalChinese);
    CHECK(groups.primary.value(QStringLiteral("Gothic JP")) == QFD::Japanese);
    CHECK(groups.primary.value(QStringLiteral("Wide Latin")) == QFD::Latin);
  }
  // Japanese UI on a Simplified Chinese system: both sections lead, the UI language's first.
  {
    const std::vector<WS> own{QFD::Japanese, QFD::SimplifiedChinese};
    const auto groups = patchy::ui::group_families_by_language(families, own, systems_of);
    CHECK(groups.order.size() >= 2 && groups.order[0] == QFD::Japanese && groups.order[1] == QFD::SimplifiedChinese);
    CHECK(groups.primary.value(QStringLiteral("Hei SC")) == QFD::SimplifiedChinese);
    CHECK(groups.primary.value(QStringLiteral("Pan CJK")) == QFD::Japanese);
  }
  // Several scripts and no Latin: the one the fewest families cover.
  {
    const QHash<int, int> counts{{static_cast<int>(QFD::Thai), 3}, {static_cast<int>(QFD::Lao), 1}};
    const std::vector<WS> own{QFD::Latin};
    CHECK(patchy::ui::primary_writing_system({QFD::Thai, QFD::Lao}, own, counts) == QFD::Lao);
    // With Latin but neither Greek nor Cyrillic (Leelawadee UI, Nirmala UI) the script still wins.
    CHECK(patchy::ui::primary_writing_system({QFD::Latin, QFD::Thai, QFD::Lao}, own, counts) == QFD::Lao);
    CHECK(patchy::ui::primary_writing_system({QFD::Latin, QFD::Greek, QFD::Thai, QFD::Lao}, own, counts) ==
          QFD::Latin);
    CHECK(patchy::ui::primary_writing_system({}, own, counts) == QFD::Symbol);
  }
  // The token reads as All Languages for the filter and never matches a writing system's key.
  CHECK(patchy::ui::is_language_sort_token(QString::fromLatin1(patchy::ui::kFontLanguageSortToken)));
  CHECK(!patchy::ui::writing_system_from_token(QString::fromLatin1(patchy::ui::kFontLanguageSortToken)).has_value());
  for (const auto system : QFontDatabase::writingSystems()) {
    CHECK(patchy::ui::writing_system_token(system) != QString::fromLatin1(patchy::ui::kFontLanguageSortToken));
  }
}

// The family rows of the full list (under the divider), in order.
QStringList full_list_families(const QListView& list) {
  QStringList out;
  for (int row = 0; row < list.model()->rowCount(); ++row) {
    const auto index = list.model()->index(row, 0);
    if (!list.isRowHidden(row) && row_kind(index) == FontPickerRowKind::family) {
      out.append(index.data(Qt::DisplayRole).toString());
    }
  }
  return out;
}

// Checks the full list's language sections: each header is followed by a family (no empty
// section), no header repeats, every family shows once; returns the headers in order.
QStringList check_language_sections(const QListView& list) {
  QStringList headers;
  QSet<QString> seen;
  auto* model = list.model();
  for (int row = 0; row < model->rowCount(); ++row) {
    if (list.isRowHidden(row)) {
      continue;
    }
    const auto index = model->index(row, 0);
    const auto kind = row_kind(index);
    CHECK(kind == FontPickerRowKind::family || kind == FontPickerRowKind::language_header ||
          kind == FontPickerRowKind::favorites_header);
    CHECK(kind != FontPickerRowKind::all_header);
    if (kind == FontPickerRowKind::language_header) {
      CHECK((model->flags(index) & (Qt::ItemIsSelectable | Qt::ItemIsEnabled)) == 0);
      CHECK(row + 1 < model->rowCount() && row_kind(model->index(row + 1, 0)) == FontPickerRowKind::family);
      const auto title = index.data(Qt::DisplayRole).toString();
      CHECK(!headers.contains(title));
      headers.append(title);
    } else if (kind == FontPickerRowKind::family) {
      const auto family = index.data(Qt::DisplayRole).toString();
      CHECK(!seen.contains(family));
      seen.insert(family);
    }
  }
  return headers;
}

void ui_font_picker_sort_by_language_groups_own_language_first() {
  register_test_fonts(TestFontRole::Verdana);
  register_test_fonts(TestFontRole::JapaneseGothic);
  register_test_fonts(TestFontRole::ChineseUi);
  register_test_fonts(TestFontRole::Wingdings);
  const StandardPathsTestMode standard_paths_test_mode;
  patchy::ui::FontStyleIndex::instance().clear();
  reset_picker_settings();
  // A Japanese UI on an English system: Japanese leads.
  const patchy::ui::ScopedOwnWritingSystemsOverride own(QStringLiteral("ja"), QStringLiteral("en_US"));
  patchy::ui::MainWindow window;
  show_window(window);
  auto* picker = type_tool_picker(window);
  CHECK(picker != nullptr);
  const auto installed = listed_families(*picker);
  const bool has_japanese =
      !patchy::ui::font_families_without_foundries(QFontDatabase::families(QFontDatabase::Japanese)).isEmpty();

  auto* popup = open_picker_popup(*picker);
  CHECK(popup != nullptr);
  auto* list = popup->findChild<QListView*>(QStringLiteral("textFontPickerList"));
  auto* search = popup->findChild<QLineEdit*>(QStringLiteral("textFontPickerSearchEdit"));
  auto* style = popup->findChild<QComboBox*>(QStringLiteral("textFontPickerStyleCombo"));
  auto* language = popup->findChild<QComboBox*>(QStringLiteral("textFontPickerLanguageCombo"));
  CHECK(list != nullptr && search != nullptr && style != nullptr && language != nullptr);
  const auto all_rows = full_list_families(*list);
  // The entry sits right under All Languages, a separator below it.
  CHECK(language->itemData(1).toString() == QString::fromLatin1(patchy::ui::kFontLanguageSortToken));
  CHECK(language->itemData(2, Qt::AccessibleDescriptionRole).toString() == QStringLiteral("separator"));
  language->setCurrentIndex(1);
  QApplication::processEvents();
  CHECK(header_rows(*list) > 0);
  auto headers = check_language_sections(*list);
  CHECK(!headers.isEmpty());
  if (has_japanese) {
    CHECK(headers.front() == QFontDatabase::writingSystemName(QFontDatabase::Japanese));
  }
  if (headers.contains(QFontDatabase::writingSystemName(QFontDatabase::Symbol))) {
    CHECK(headers.back() == QFontDatabase::writingSystemName(QFontDatabase::Symbol));
  }
  // The same families as All Languages, each once: the list keeps its length.
  auto grouped = full_list_families(*list);
  CHECK(grouped.size() == all_rows.size());
  CHECK(QSet<QString>(grouped.cbegin(), grouped.cend()) == QSet<QString>(all_rows.cbegin(), all_rows.cend()));
  save_widget_artifact("issue865_sort_by_language", *popup);
  {
    // The open Language list with the new entry, as the screen shows it.
    language->showPopup();
    QApplication::processEvents();
    save_image_artifact("issue865_language_list_sort_entry", grab_popup_with_open_list(*popup, *language));
    language->hidePopup();
    QApplication::processEvents();
  }

  // Arrow keys and page jumps never rest on a header.
  search->setFocus();
  list->setCurrentIndex(QModelIndex());
  for (int step = 0; step < std::min<int>(40, static_cast<int>(grouped.size())); ++step) {
    QTest::keyClick(search, Qt::Key_Down);
    CHECK(row_kind(list->currentIndex()) == FontPickerRowKind::family);
  }
  // Down from the last font of a section steps over the next header, Up steps back.
  for (int row = 1; row < list->model()->rowCount(); ++row) {
    if (row_kind(list->model()->index(row, 0)) == FontPickerRowKind::language_header) {
      list->setCurrentIndex(list->model()->index(row - 1, 0));
      QTest::keyClick(search, Qt::Key_Down);
      CHECK(list->currentIndex().row() == row + 1);
      QTest::keyClick(search, Qt::Key_Up);
      CHECK(list->currentIndex().row() == row - 1);
      break;
    }
  }
  for (int step = 0; step < 3; ++step) {
    QTest::keyClick(search, Qt::Key_PageDown);
    CHECK(row_kind(list->currentIndex()) == FontPickerRowKind::family);
  }
  for (int step = 0; step < 6; ++step) {
    QTest::keyClick(search, Qt::Key_PageUp);
    CHECK(row_kind(list->currentIndex()) == FontPickerRowKind::family);
  }
  for (int step = 0; step < 40; ++step) {
    QTest::keyClick(search, Qt::Key_Up);
    CHECK(row_kind(list->currentIndex()) == FontPickerRowKind::family);
  }

  // The Style filter applies inside the sections; a section left empty has no header.
  style->setCurrentIndex(style->findData(QStringLiteral("monospace")));
  QApplication::processEvents();
  check_language_sections(*list);
  for (const auto& family : full_list_families(*list)) {
    CHECK(QFontDatabase::isFixedPitch(family));
  }
  style->setCurrentIndex(0);
  QApplication::processEvents();

  // While searching the matches keep their headers.
  if (!installed.isEmpty()) {
    const auto first = installed.front().left(3);
    search->setText(first);
    QApplication::processEvents();
    const auto matches = full_list_families(*list);
    CHECK(!matches.isEmpty());
    CHECK(row_kind(list->model()->index(0, 0)) == FontPickerRowKind::language_header);
    check_language_sections(*list);
    search->clear();
    QApplication::processEvents();
  }

  // Recent stays in its pane above; the language headers take the place of "All Fonts".
  popup->close();
  QApplication::processEvents();
  CHECK(patchy::ui::app_settings().value(QString::fromLatin1(patchy::ui::kFontPickerLanguageFilterKey)).toString() ==
        QString::fromLatin1(patchy::ui::kFontLanguageSortToken));
  patchy::ui::record_recent_font_family(installed.front());
  auto* reopened = open_picker_popup(*picker);
  CHECK(reopened != nullptr);
  auto* reopened_language = reopened->findChild<QComboBox*>(QStringLiteral("textFontPickerLanguageCombo"));
  auto* reopened_list = reopened->findChild<QListView*>(QStringLiteral("textFontPickerList"));
  CHECK(reopened_language->currentData().toString() == QString::fromLatin1(patchy::ui::kFontLanguageSortToken));
  auto* pinned = pinned_list(*reopened);
  CHECK(pinned != nullptr && pinned->isVisible() && pinned->model()->rowCount() == 2);
  CHECK(row_kind(reopened_list->model()->index(0, 0)) == FontPickerRowKind::recent_header);
  CHECK(row_kind(reopened_list->model()->index(2, 0)) == FontPickerRowKind::language_header);
  CHECK(check_language_sections(*reopened_list) == headers);
  CHECK(full_list_families(*reopened_list).size() == all_rows.size());

  // The Favorites view groups its favorites the same way, under the Favorites header.
  auto* favorites = reopened->findChild<QToolButton*>(QStringLiteral("textFontPickerFavoritesButton"));
  CHECK(favorites != nullptr);
  patchy::ui::set_favorite_font_family(installed.front(), true);
  reopened->close();
  QApplication::processEvents();
  reopened = open_picker_popup(*picker);
  CHECK(reopened != nullptr);
  favorites = reopened->findChild<QToolButton*>(QStringLiteral("textFontPickerFavoritesButton"));
  reopened_list = reopened->findChild<QListView*>(QStringLiteral("textFontPickerList"));
  favorites->setChecked(true);
  QApplication::processEvents();
  CHECK(row_kind(reopened_list->model()->index(0, 0)) == FontPickerRowKind::favorites_header);
  CHECK(row_kind(reopened_list->model()->index(1, 0)) == FontPickerRowKind::language_header);
  CHECK(full_list_families(*reopened_list) == QStringList{installed.front()});
  check_language_sections(*reopened_list);
  favorites->setChecked(false);
  reopened->close();
  QApplication::processEvents();
  patchy::ui::set_favorite_font_family(installed.front(), false);
  patchy::ui::FontStyleIndex::instance().clear();
  reset_picker_settings();
}

// The sticky section header (GitHub issue 865 follow-up): while a section's own header has
// scrolled out above the full list, the list's top shows it; the next header pushes it out.
void ui_font_picker_sort_by_language_sticky_header_shows_the_section() {
  register_test_fonts(TestFontRole::Verdana);
  register_test_fonts(TestFontRole::JapaneseGothic);
  register_test_fonts(TestFontRole::Wingdings);
  const StandardPathsTestMode standard_paths_test_mode;
  patchy::ui::FontStyleIndex::instance().clear();
  reset_picker_settings();
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QString::fromLatin1(patchy::ui::kFontPickerLanguageFilterKey),
                      QString::fromLatin1(patchy::ui::kFontLanguageSortToken));
  }
  const patchy::ui::ScopedOwnWritingSystemsOverride own(QStringLiteral("ja"), QStringLiteral("en_US"));
  patchy::ui::MainWindow window;
  show_window(window);
  auto* picker = type_tool_picker(window);
  CHECK(picker != nullptr);
  auto* popup = open_picker_popup(*picker);
  CHECK(popup != nullptr);
  auto* list = popup->findChild<QListView*>(QStringLiteral("textFontPickerList"));
  auto* search = popup->findChild<QLineEdit*>(QStringLiteral("textFontPickerSearchEdit"));
  auto* language = popup->findChild<QComboBox*>(QStringLiteral("textFontPickerLanguageCombo"));
  auto* sticky = popup->findChild<QWidget*>(QStringLiteral("textFontPickerStickyHeader"));
  CHECK(list != nullptr && search != nullptr && language != nullptr && sticky != nullptr);
  CHECK(language->currentData().toString() == QString::fromLatin1(patchy::ui::kFontLanguageSortToken));
  CHECK(sticky->parentWidget() == list);
  CHECK(sticky->focusPolicy() == Qt::NoFocus);
  auto* model = list->model();
  const auto viewport = list->viewport();

  // A section long enough to scroll inside, with a header after it.
  std::vector<int> headers;
  for (int row = 0; row < model->rowCount(); ++row) {
    if (row_kind(model->index(row, 0)) == FontPickerRowKind::language_header) {
      headers.push_back(row);
    }
  }
  int first = -1;
  int next = -1;
  for (std::size_t i = 0; i + 1 < headers.size(); ++i) {
    if (headers[i + 1] - headers[i] > 5) {
      first = headers[i];
      next = headers[i + 1];
      break;
    }
  }
  if (first < 0 || list->verticalScrollBar()->maximum() == 0) {
    popup->close();
    reset_picker_settings();
    patchy::test::skip("no language section here is long enough to scroll inside");
  }
  const int row_height = list->visualRect(model->index(first, 0)).height();
  CHECK(row_height > 0);
  const auto title = [model](int row) { return model->index(row, 0).data(Qt::DisplayRole).toString(); };
  const auto sticky_top_in_viewport = [&] { return viewport->mapFrom(list, sticky->geometry().topLeft()).y(); };

  // At the top the section's own header shows: no sticky header.
  list->scrollTo(model->index(first, 0), QAbstractItemView::PositionAtTop);
  QApplication::processEvents();
  CHECK(list->visualRect(model->index(first, 0)).top() == 0);
  CHECK(!sticky->isVisible());

  // In the middle of the section its header sits at the top of the list, full height.
  list->scrollTo(model->index(first + 3, 0), QAbstractItemView::PositionAtTop);
  QApplication::processEvents();
  CHECK(sticky->isVisible());
  CHECK(sticky->accessibleName() == title(first));
  CHECK(sticky_top_in_viewport() == 0);
  CHECK(sticky->height() == row_height);
  CHECK(sticky->width() == viewport->width());
  save_widget_artifact("issue865_sticky_language_header", *popup);

  // At the boundary the next header pushes it up: no overlap.
  auto* bar = list->verticalScrollBar();
  const int next_top = list->visualRect(model->index(next, 0)).top();
  if (bar->value() + next_top + row_height <= bar->maximum()) {
    bar->setValue(bar->value() + next_top - row_height / 2);
    QApplication::processEvents();
    CHECK(list->visualRect(model->index(next, 0)).top() == row_height / 2);
    CHECK(sticky->isVisible());
    CHECK(sticky->accessibleName() == title(first));
    CHECK(sticky->height() == row_height / 2);  // only the part above the next header
    save_widget_artifact("issue865_sticky_language_header_handover", *popup);
    // Past it the next header takes over once it has left the top.
    bar->setValue(bar->value() + row_height);
    QApplication::processEvents();
    CHECK(sticky->isVisible());
    CHECK(sticky->accessibleName() == title(next));
    CHECK(sticky->height() == row_height);
    // Further into that section (Latin under a Japanese UI, for the review capture).
    bool same_section = next + 6 < model->rowCount();
    for (int row = next + 1; same_section && row <= next + 6; ++row) {
      same_section = row_kind(model->index(row, 0)) == FontPickerRowKind::family;
    }
    if (same_section) {
      list->scrollTo(model->index(next + 4, 0), QAbstractItemView::PositionAtTop);
      QApplication::processEvents();
      CHECK(sticky->isVisible() && sticky->accessibleName() == title(next));
      save_widget_artifact("issue865_sticky_language_header_second_section", *popup);
    }
  } else {
    std::cout << "  note: no room to scroll past the next header; handover not checked\n";
  }

  // The highlighted row never ends up under it: Up from the top row of a section's middle,
  // and Page Down.
  list->scrollTo(model->index(first + 4, 0), QAbstractItemView::PositionAtTop);
  list->setCurrentIndex(model->index(first + 4, 0));
  QApplication::processEvents();
  for (int step = 0; step < 3; ++step) {
    QTest::keyClick(search, Qt::Key_Up);
    QApplication::processEvents();
    const auto rect = list->visualRect(list->currentIndex());
    CHECK(rect.top() >= (sticky->isVisible() ? sticky->height() : 0));
  }
  for (int step = 0; step < 3; ++step) {
    QTest::keyClick(search, Qt::Key_PageDown);
    QApplication::processEvents();
    const auto rect = list->visualRect(list->currentIndex());
    CHECK(row_kind(list->currentIndex()) == FontPickerRowKind::family);
    CHECK(rect.top() >= (sticky->isVisible() ? sticky->height() : 0));
    CHECK(rect.bottom() <= viewport->height());
  }
  for (int step = 0; step < 3; ++step) {
    QTest::keyClick(search, Qt::Key_PageUp);
    QApplication::processEvents();
    const auto rect = list->visualRect(list->currentIndex());
    CHECK(rect.top() >= (sticky->isVisible() ? sticky->height() : 0));
  }

  // A click on it brings the section's own header back into view.
  list->scrollTo(model->index(first + 3, 0), QAbstractItemView::PositionAtTop);
  QApplication::processEvents();
  CHECK(sticky->isVisible());
  QTest::mouseClick(sticky, Qt::LeftButton, Qt::NoModifier, QPoint(20, sticky->height() / 2));
  QApplication::processEvents();
  CHECK(list->visualRect(model->index(first, 0)).top() == 0);
  CHECK(!sticky->isVisible());
  CHECK(popup->isVisible());  // nothing picked

  // Outside Sort by Language there is none.
  list->scrollTo(model->index(first + 3, 0), QAbstractItemView::PositionAtTop);
  QApplication::processEvents();
  CHECK(sticky->isVisible());
  language->setCurrentIndex(0);  // All Languages
  QApplication::processEvents();
  bar->setValue(bar->maximum() / 2);
  QApplication::processEvents();
  CHECK(!sticky->isVisible());
  popup->close();
  QApplication::processEvents();
  patchy::ui::FontStyleIndex::instance().clear();
  reset_picker_settings();
}

}  // namespace

std::vector<patchy::test::TestCase> font_picker_filter_tests() {
  return {
      {"ui_font_family_without_foundry_strips_qt_suffix", ui_font_family_without_foundry_strips_qt_suffix},
      {"ui_font_picker_lists_plain_family_names", ui_font_picker_lists_plain_family_names},
      {"ui_font_picker_foundry_duplicates_review_capture", ui_font_picker_foundry_duplicates_review_capture},
      {"ui_font_picker_recent_section_orders_skips_and_persists",
       ui_font_picker_recent_section_orders_skips_and_persists},
      {"ui_font_picker_style_and_language_filters_persist", ui_font_picker_style_and_language_filters_persist},
      {"ui_font_picker_recent_separator_reads_in_both_schemes", ui_font_picker_recent_separator_reads_in_both_schemes},
      {"ui_font_picker_filter_lists_scroll_keep_enter_and_offer_other",
       ui_font_picker_filter_lists_scroll_keep_enter_and_offer_other},
      {"ui_font_picker_favorite_star_toggles_without_picking", ui_font_picker_favorite_star_toggles_without_picking},
      {"ui_font_picker_favorites_view_filters_and_persists", ui_font_picker_favorites_view_filters_and_persists},
      {"ui_font_picker_recent_remove_button_keeps_popup_open", ui_font_picker_recent_remove_button_keeps_popup_open},
      {"ui_font_picker_hidden_matches_hint_counts_and_resets", ui_font_picker_hidden_matches_hint_counts_and_resets},
      {"ui_font_picker_extra_sections_sit_above_recent_and_follow_its_rules",
       ui_font_picker_extra_sections_sit_above_recent_and_follow_its_rules},
      {"ui_font_english_name_comes_from_the_name_table", ui_font_english_name_comes_from_the_name_table},
      {"ui_font_english_name_reads_a_system_font_if_available", ui_font_english_name_reads_a_system_font_if_available},
      {"ui_font_english_name_of_keyankeitian_if_available", ui_font_english_name_of_keyankeitian_if_available},
      {"ui_font_display_names_round_trip_to_the_listed_family", ui_font_display_names_round_trip_to_the_listed_family},
      {"ui_font_picker_shows_english_names_when_enabled", ui_font_picker_shows_english_names_when_enabled},
      {"ui_font_picker_folds_a_same_face_twin", ui_font_picker_folds_a_same_face_twin},
      {"ui_preferences_show_font_names_in_english_checkbox", ui_preferences_show_font_names_in_english_checkbox},
      {"ui_font_picker_symbol_faces_show_a_readable_name", ui_font_picker_symbol_faces_show_a_readable_name},
      {"ui_font_picker_recent_pane_stays_in_view", ui_font_picker_recent_pane_stays_in_view},
      {"ui_font_picker_recent_pane_divider_drags_and_persists",
       ui_font_picker_recent_pane_divider_drags_and_persists},
      {"ui_font_language_groups_pick_one_section_per_family", ui_font_language_groups_pick_one_section_per_family},
      {"ui_font_picker_sort_by_language_groups_own_language_first",
       ui_font_picker_sort_by_language_groups_own_language_first},
      {"ui_font_picker_sort_by_language_sticky_header_shows_the_section",
       ui_font_picker_sort_by_language_sticky_header_shows_the_section},
  };
}
