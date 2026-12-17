// The visibility eye of the Layers panel, the Channels panel and the Layer Styles rows
// (GitHub issue 715): a hidden layer's eye has to read differently from a visible one at a
// glance, in every scheme and bundled theme, at 100% and on a 2x screen.
#include "core/layer.hpp"
#include "ui/action_icons.hpp"
#include "ui/main_window.hpp"
#include "ui/theme_file.hpp"
#include "ui/theme_manager.hpp"
#include "ui/theme_palette.hpp"
#include "test_harness.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

#include <QApplication>
#include <QColor>
#include <QEvent>
#include <QImage>
#include <QLabel>
#include <QListWidget>
#include <QListWidgetItem>
#include <QPainter>
#include <QPixmap>
#include <QRect>
#include <QRegion>
#include <QStatusBar>
#include <QString>
#include <QToolButton>
#include <QToolTip>
#include <QWidget>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace patchy::test::ui;

// Four rows, top to bottom: Title (visible), Sketch (hidden), Photo (visible), Paper (hidden).
patchy::Document eye_rows_document() {
  patchy::Document document(160, 120, patchy::PixelFormat::rgb8());
  auto& paper =
      document.add_pixel_layer("Paper", solid_pixels(160, 120, patchy::PixelFormat::rgb8(), QColor(238, 234, 224)));
  paper.set_visible(false);
  document.add_pixel_layer("Photo", solid_pixels(160, 120, patchy::PixelFormat::rgba8(), QColor(70, 130, 190)));
  auto& sketch =
      document.add_pixel_layer("Sketch", solid_pixels(160, 120, patchy::PixelFormat::rgba8(), QColor(210, 90, 60)));
  sketch.set_visible(false);
  document.add_pixel_layer("Title", solid_pixels(160, 120, patchy::PixelFormat::rgba8(), QColor(80, 170, 100)));
  return document;
}

// A layer whose style lists an enabled and a disabled effect, for the Layer Styles rows.
patchy::Document styled_rows_document() {
  patchy::Document document(64, 48, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("Background", solid_pixels(64, 48, patchy::PixelFormat::rgb8(), QColor(255, 255, 255)));
  auto& badge =
      document.add_pixel_layer("Badge", solid_pixels(64, 48, patchy::PixelFormat::rgba8(), QColor(220, 40, 40)));
  patchy::LayerStroke stroke;
  stroke.enabled = false;
  stroke.size = 3.0F;
  stroke.color = patchy::RgbColor{20, 40, 220};
  badge.layer_style().strokes.push_back(stroke);
  patchy::LayerColorOverlay overlay;
  overlay.enabled = true;
  overlay.color = patchy::RgbColor{20, 200, 40};
  badge.layer_style().color_overlays.push_back(overlay);
  document.set_active_layer(badge.id());
  return document;
}

// `rect` of `widget` at 100% and, as a 2x screen paints it, at 200%.
void save_region_shots(const std::string& name, QWidget& widget, QRect rect) {
  rect = rect.intersected(widget.rect());
  if (rect.isEmpty()) {
    patchy::test::report_failure("capture '" + name + "' has nothing to show");
    return;
  }
  for (const int scale : {1, 2}) {
    QPixmap shot(rect.size() * scale);
    shot.setDevicePixelRatio(scale);
    shot.fill(Qt::transparent);
    widget.render(&shot, QPoint(), QRegion(rect));
    save_image_artifact(name + (scale == 1 ? "_100" : "_200"), shot.toImage());
  }
}

struct ShotTheme {
  const char* label;
  patchy::ui::ColorSchemePreference scheme;
  const char* bundled;  // a bundled theme's file name, or null for the plain scheme
};

constexpr std::array<ShotTheme, 4> kShotThemes{{
    {"dark", patchy::ui::ColorSchemePreference::Dark, nullptr},
    {"light", patchy::ui::ColorSchemePreference::Light, nullptr},
    {"medium_gray", patchy::ui::ColorSchemePreference::Dark, "medium-gray.patchytheme"},
    {"high_contrast", patchy::ui::ColorSchemePreference::Dark, "high-contrast.patchytheme"},
}};

void apply_shot_theme(const ShotTheme& shot_theme) {
  auto& manager = patchy::ui::ThemeManager::instance();
  manager.clear_custom_theme(/*persist=*/false);
  ColorSchemeRestorer::apply(shot_theme.scheme);
  if (shot_theme.bundled != nullptr) {
    const QString id = patchy::ui::kBundledThemeIdPrefix + QString::fromLatin1(shot_theme.bundled);
    const auto loaded = patchy::ui::load_theme_by_id(id);
    CHECK(loaded.theme.has_value());
    if (loaded.theme) {
      manager.set_custom_theme(id, *loaded.theme, /*persist=*/false);
    }
  }
  QApplication::processEvents();
}

[[nodiscard]] double relative_luminance(const QColor& color) {
  const auto channel = [](double value) {
    return value <= 0.03928 ? value / 12.92 : std::pow((value + 0.055) / 1.055, 2.4);
  };
  return 0.2126 * channel(color.redF()) + 0.7152 * channel(color.greenF()) + 0.0722 * channel(color.blueF());
}

[[nodiscard]] double contrast_ratio(const QColor& first, const QColor& second) {
  const double a = relative_luminance(first);
  const double b = relative_luminance(second);
  return (std::max(a, b) + 0.05) / (std::min(a, b) + 0.05);
}

// The eye's two colors against a layer row, in Dark, Light and every bundled theme: the
// visible eye is strong ink, the hidden one at most a third of its contrast, and the hidden
// one still shows on a plain row and on a selected row. Light used to derive both from Dark
// and landed them 2.5 times apart; Medium Gray and High Contrast about 2 times.
void ui_layer_eye_hidden_reads_weaker_in_every_theme() {
  struct NamedPalette {
    QString name;
    patchy::ui::ThemePalette palette;
  };
  std::vector<NamedPalette> palettes{{QStringLiteral("Dark"), patchy::ui::dark_palette()},
                                     {QStringLiteral("Light"), patchy::ui::light_palette()}};
  const auto bundled = patchy::ui::bundled_theme_file_names();
  CHECK(bundled.size() >= 8);
  for (const auto& name : bundled) {
    const auto loaded = patchy::ui::load_theme_by_id(patchy::ui::kBundledThemeIdPrefix + name);
    CHECK(loaded.theme.has_value());
    if (loaded.theme) {
      palettes.push_back({name, loaded.theme->palette});
    }
  }

  constexpr double kMinimumVisible = 6.0;           // the visible eye on a row
  constexpr double kMinimumSeparation = 3.0;        // visible contrast over hidden contrast
  constexpr double kMinimumHidden = 1.8;            // the hidden eye on a row
  constexpr double kMinimumHiddenOnSelected = 1.5;  // and on a selected row
  for (const auto& [name, palette] : palettes) {
    const double visible = contrast_ratio(palette.layer_eye_on, palette.layer_row_bg);
    const double hidden = contrast_ratio(palette.layer_eye_off, palette.layer_row_bg);
    const double hidden_selected = contrast_ratio(palette.layer_eye_off, palette.layer_row_selected_bg);
    const bool ok = visible >= kMinimumVisible && visible / hidden >= kMinimumSeparation &&
                    hidden >= kMinimumHidden && hidden_selected >= kMinimumHiddenOnSelected;
    if (!ok) {
      fprintf(stderr,
              "  %s: visible %.2f (want >= %.1f), hidden %.2f (want >= %.1f), visible/hidden %.2f (want >= %.1f), "
              "hidden on a selected row %.2f (want >= %.1f)\n",
              name.toUtf8().constData(), visible, kMinimumVisible, hidden, kMinimumHidden, visible / hidden,
              kMinimumSeparation, hidden_selected, kMinimumHiddenOnSelected);
    }
    CHECK(ok);
  }
}

// The glyphs themselves, at the sizes the panels draw them and on a 2x screen: the visible eye
// is an open almond with a solid pupil and clear space between the two; the hidden one is a
// closed lid, lower, lighter and a different outline (not the same eye struck through).
void ui_layer_eye_icons_read_as_open_and_closed() {
  const auto render = [](const char* name, int size, qreal ratio) {
    return patchy::ui::simple_icon(QString::fromLatin1(name), QColor(Qt::white))
        .pixmap(QSize(size, size), ratio)
        .toImage()
        .convertToFormat(QImage::Format_ARGB32);
  };
  const auto is_ink = [](const QImage& image, int x, int y) { return image.pixelColor(x, y).alpha() > 96; };
  struct Ink {
    QRect bounds;
    int count = 0;
  };
  const auto ink_of = [&](const QImage& image) {
    Ink ink;
    for (int y = 0; y < image.height(); ++y) {
      for (int x = 0; x < image.width(); ++x) {
        if (is_ink(image, x, y)) {
          ink.bounds = ink.bounds.united(QRect(x, y, 1, 1));
          ++ink.count;
        }
      }
    }
    return ink;
  };

  // The sizes in use (16 nested rows, 18 Channels, 20 layer rows) at 100%, 150% and 200%.
  constexpr std::array<std::pair<int, double>, 8> kSizes{
      {{16, 1.0}, {18, 1.0}, {20, 1.0}, {16, 1.5}, {20, 1.5}, {16, 2.0}, {18, 2.0}, {20, 2.0}}};
  for (const auto& [size, ratio] : kSizes) {
    const auto open = render("eye", size, ratio);
    const auto closed = render("eyeOff", size, ratio);
    const int extent = open.width();
    CHECK(extent == qRound(size * ratio) && closed.width() == extent);
    const int centre = extent / 2;
    const auto open_ink = ink_of(open);
    const auto closed_ink = ink_of(closed);
    CHECK(open_ink.count > 0 && closed_ink.count > 0);
    if (open_ink.count == 0 || closed_ink.count == 0) {
      continue;
    }

    // Open: a solid pupil, and between it and the upper lid a pixel that is clear.
    const int pupil = open.pixelColor(centre, centre).alpha();
    int clearest = 255;
    for (int y = open_ink.bounds.top(); y < centre; ++y) {
      clearest = std::min(clearest, open.pixelColor(centre, y).alpha());
    }
    const double open_width = static_cast<double>(open_ink.bounds.width()) / extent;
    const double open_height = static_cast<double>(open_ink.bounds.height()) / extent;

    // Closed: no pupil, nothing in the upper part of the icon, little shared with the open eye.
    const int closed_centre = closed.pixelColor(centre, centre).alpha();
    const double closed_top = static_cast<double>(closed_ink.bounds.top()) / extent;
    int shared = 0;
    for (int y = 0; y < extent; ++y) {
      for (int x = 0; x < extent; ++x) {
        shared += is_ink(closed, x, y) && is_ink(open, x, y) ? 1 : 0;
      }
    }
    const double shared_part = static_cast<double>(shared) / closed_ink.count;
    const double ink_part = static_cast<double>(closed_ink.count) / open_ink.count;

    const bool ok = pupil >= 200 && clearest <= 48 && open_width >= 0.80 && open_height >= 0.45 &&
                    closed_centre <= 48 && closed_top >= 0.28 && shared_part <= 0.6 && ink_part <= 0.7;
    if (!ok) {
      fprintf(stderr,
              "  %d px at %.0f%%: pupil %d, clearest %d, open %.2f x %.2f, closed centre %d, closed top %.2f, "
              "shared %.2f, closed/open ink %.2f\n",
              size, ratio * 100.0, pupil, clearest, open_width, open_height, closed_centre, closed_top, shared_part,
              ink_part);
    }
    CHECK(ok);
  }
}

// The row's eye button keeps the box the stylesheet gives it (22 px inside a 1 px border), so
// the hit zone and the row height are what they were, and draws a 20 px eye in it; the Layer
// Styles rows' eyes keep theirs (20 px inside the border) with a 16 px eye.
void ui_layer_eye_fills_its_button() {
  auto&& [window, canvas] = ShownWindowFixture{};
  window.add_document_session(styled_rows_document(), QStringLiteral("Styles"));
  QApplication::processEvents();
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  if (layer_list == nullptr) {
    return;
  }
  for (int index = 0; index < layer_list->count(); ++index) {
    auto* row = layer_list->itemWidget(layer_list->item(index));
    auto* eye = row != nullptr ? row->findChild<QToolButton*>(QStringLiteral("layerVisibilityCheck")) : nullptr;
    CHECK(eye != nullptr);
    if (eye == nullptr) {
      continue;
    }
    CHECK(eye->size() == QSize(24, 24));
    CHECK(eye->iconSize() == QSize(20, 20));
    // The eye's ink is at least 16 px wide at 100% (it was 12).
    const auto image = eye->icon().pixmap(eye->iconSize(), 1.0).toImage();
    int left = image.width();
    int right = -1;
    for (int y = 0; y < image.height(); ++y) {
      for (int x = 0; x < image.width(); ++x) {
        if (image.pixelColor(x, y).alpha() > 96) {
          left = std::min(left, x);
          right = std::max(right, x);
        }
      }
    }
    CHECK(right - left + 1 >= 16);
  }
  auto* badge = layer_list->itemWidget(require_layer_item(*layer_list, QStringLiteral("Badge")));
  auto* disclosure =
      badge != nullptr ? badge->findChild<QToolButton*>(QStringLiteral("layerEffectsDisclosureButton")) : nullptr;
  CHECK(disclosure != nullptr);
  if (disclosure == nullptr) {
    return;
  }
  if (!disclosure->isChecked()) {
    const auto global = disclosure->mapToGlobal(disclosure->rect().center());
    click_widget_like_a_user(*layer_list->viewport(), layer_list->viewport()->mapFromGlobal(global));
    for (int pass = 0; pass < 4; ++pass) {
      QApplication::processEvents();
    }
  }
  badge = layer_list->itemWidget(require_layer_item(*layer_list, QStringLiteral("Badge")));
  CHECK(badge != nullptr);
  if (badge == nullptr) {
    return;
  }
  int nested = 0;
  for (auto* button : badge->findChildren<QToolButton*>()) {
    if (button->objectName() == QStringLiteral("layerVisibilityCheck") || !button->isCheckable() ||
        button->icon().isNull() || button->iconSize() != QSize(16, 16)) {
      continue;
    }
    CHECK(button->size() == QSize(22, 22));
    ++nested;
  }
  // The Layer Styles header's eye and one per effect (Stroke, Color Overlay).
  CHECK(nested >= 3);
}

// Card pictures (artifacts issue715_*): the layer rows with visible and hidden layers in Dark,
// Light and two bundled themes, plus the Layer Styles rows and the Channels panel, each at 100%
// and 200%.
void ui_layer_eye_issue_715_shots() {
  ColorSchemeRestorer restore_scheme;
  for (const auto& shot_theme : kShotThemes) {
    apply_shot_theme(shot_theme);
    const std::string prefix = std::string("issue715_") + shot_theme.label;
    {
      auto&& [window, canvas] = ShownWindowFixture{};
      patchy::ui::MainWindowTestAccess::panel_column(window)->set_panel_expanded(QStringLiteral("colorDock"), false);
      window.add_document_session(eye_rows_document(), QStringLiteral("Eyes"));
      QApplication::processEvents();
      auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
      CHECK(layer_list != nullptr);
      if (layer_list == nullptr) {
        continue;
      }
      const auto rows_rect = [&] {
        QRect rect;
        for (int row = 0; row < layer_list->count(); ++row) {
          rect = rect.united(layer_list->visualItemRect(layer_list->item(row)));
        }
        rect.setWidth(std::min(rect.width(), 230));
        return QRect(layer_list->viewport()->mapTo(layer_list, rect.topLeft()), rect.size()).adjusted(-2, -2, 2, 2);
      };
      const auto select = [&](const char* name) {
        auto* item = require_layer_item(*layer_list, QString::fromLatin1(name));
        layer_list->clearSelection();
        layer_list->setCurrentItem(item);
        item->setSelected(true);
        QApplication::processEvents();
      };
      select("Photo");
      save_region_shots(prefix + "_rows", *layer_list, rows_rect());
      // The hardest case for the hidden eye's color: a hidden layer's row selected.
      select("Sketch");
      save_region_shots(prefix + "_rows_hidden_selected", *layer_list, rows_rect());
      if (auto* panel = window.findChild<QWidget*>(QStringLiteral("layersPanel")); panel != nullptr) {
        save_widget_artifact(prefix + "_layers_panel", *panel);
      }

      patchy::ui::MainWindowTestAccess::show_panel(window, QStringLiteral("channelsDock"));
      QApplication::processEvents();
      auto* channels = window.findChild<QListWidget*>(QStringLiteral("channelList"));
      CHECK(channels != nullptr);
      if (channels != nullptr && channels->count() >= 4) {
        // Hide Blue through its eye, so the list shows both states.
        const auto blue = channels->visualItemRect(channels->item(3));
        click_widget_like_a_user(*channels->viewport(), QPoint(blue.left() + 10, blue.center().y()));
        QApplication::processEvents();
        QRect rect;
        for (int row = 0; row < channels->count(); ++row) {
          rect = rect.united(channels->visualItemRect(channels->item(row)));
        }
        rect.setWidth(std::min(rect.width(), 230));
        save_region_shots(prefix + "_channels", *channels,
                          QRect(channels->viewport()->mapTo(channels, rect.topLeft()), rect.size()).adjusted(-2, -2, 2, 2));
      }
    }
    {
      auto&& [window, canvas] = ShownWindowFixture{};
      patchy::ui::MainWindowTestAccess::panel_column(window)->set_panel_expanded(QStringLiteral("colorDock"), false);
      window.add_document_session(styled_rows_document(), QStringLiteral("Styles"));
      QApplication::processEvents();
      auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
      CHECK(layer_list != nullptr);
      if (layer_list == nullptr) {
        continue;
      }
      auto* row = layer_list->itemWidget(require_layer_item(*layer_list, QStringLiteral("Badge")));
      auto* disclosure =
          row != nullptr ? row->findChild<QToolButton*>(QStringLiteral("layerEffectsDisclosureButton")) : nullptr;
      CHECK(disclosure != nullptr);
      if (disclosure != nullptr && !disclosure->isChecked()) {
        const auto global = disclosure->mapToGlobal(disclosure->rect().center());
        click_widget_like_a_user(*layer_list->viewport(), layer_list->viewport()->mapFromGlobal(global));
        for (int pass = 0; pass < 4; ++pass) {
          QApplication::processEvents();
        }
      }
      QRect rect;
      for (int index = 0; index < layer_list->count(); ++index) {
        rect = rect.united(layer_list->visualItemRect(layer_list->item(index)));
      }
      rect.setWidth(std::min(rect.width(), 230));
      save_region_shots(prefix + "_style_rows", *layer_list,
                        QRect(layer_list->viewport()->mapTo(layer_list, rect.topLeft()), rect.size()).adjusted(-2, -2, 2, 2));
    }
  }
  patchy::ui::ThemeManager::instance().clear_custom_theme(/*persist=*/false);
}

// A hidden folder and what it holds (local-085). Rows, top to bottom: Title, Props (hidden
// folder), Shelf (folder), Books, Chair (hidden), Lamp, Paper.
struct HiddenFolderIds {
  patchy::LayerId paper{0};
  patchy::LayerId props{0};
  patchy::LayerId lamp{0};
  patchy::LayerId chair{0};
  patchy::LayerId shelf{0};
  patchy::LayerId books{0};
  patchy::LayerId title{0};
};

HiddenFolderIds build_hidden_folder_document(patchy::Document& document) {
  HiddenFolderIds ids;
  const auto tile = [&](const char* name, QColor color) {
    return patchy::Layer(document.allocate_layer_id(), name,
                         solid_pixels(48, 48, patchy::PixelFormat::rgba8(), color));
  };
  ids.paper =
      document.add_pixel_layer("Paper", solid_pixels(160, 120, patchy::PixelFormat::rgb8(), QColor(238, 234, 224)))
          .id();
  patchy::Layer props(document.allocate_layer_id(), "Props", patchy::LayerKind::Group);
  ids.props = props.id();
  props.set_visible(false);
  auto lamp = tile("Lamp", QColor(230, 190, 60));
  ids.lamp = lamp.id();
  props.add_child(std::move(lamp));
  auto chair = tile("Chair", QColor(150, 90, 50));
  chair.set_visible(false);
  ids.chair = chair.id();
  props.add_child(std::move(chair));
  patchy::Layer shelf(document.allocate_layer_id(), "Shelf", patchy::LayerKind::Group);
  ids.shelf = shelf.id();
  auto books = tile("Books", QColor(60, 110, 180));
  ids.books = books.id();
  shelf.add_child(std::move(books));
  props.add_child(std::move(shelf));
  document.add_layer(std::move(props));
  ids.title =
      document.add_pixel_layer("Title", solid_pixels(160, 120, patchy::PixelFormat::rgba8(), QColor(80, 170, 100)))
          .id();
  return ids;
}

QToolButton* row_eye(QListWidget& layer_list, const char* layer_name) {
  auto* row = layer_list.itemWidget(require_layer_item(layer_list, QString::fromLatin1(layer_name)));
  auto* eye = row != nullptr ? row->findChild<QToolButton*>(QStringLiteral("layerVisibilityCheck")) : nullptr;
  CHECK(eye != nullptr);
  return eye;
}

// A real press and release on the eye, so the list's own press handling runs. The handlers
// are deferred and a folder's rebuilds the rows: fetch the widgets again afterwards.
void click_row_eye(QListWidget& layer_list, const char* layer_name) {
  auto* eye = row_eye(layer_list, layer_name);
  if (eye == nullptr) {
    return;
  }
  const auto center = eye->rect().center();
  send_mouse(*eye, QEvent::MouseButtonPress, center, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*eye, QEvent::MouseButtonRelease, center, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  QApplication::processEvents();
}

[[nodiscard]] bool eye_dimmed(const QToolButton* eye) {
  return eye != nullptr && eye->property("layerEyeDimmed").toBool();
}

[[nodiscard]] bool layer_shows(patchy::Document& document, patchy::LayerId id) {
  const auto* layer = std::as_const(document).find_layer(id);
  CHECK(layer != nullptr);
  return layer != nullptr && layer->visible();
}

[[nodiscard]] QImage eye_icon_image(const QToolButton& eye) {
  return eye.icon().pixmap(eye.iconSize(), 1.0).toImage().convertToFormat(QImage::Format_ARGB32);
}

// The mean color of the icon's ink (the thin closed lid has few fully solid pixels).
[[nodiscard]] QColor icon_ink(const QImage& image) {
  qint64 red = 0;
  qint64 green = 0;
  qint64 blue = 0;
  qint64 count = 0;
  for (int y = 0; y < image.height(); ++y) {
    for (int x = 0; x < image.width(); ++x) {
      const auto pixel = image.pixelColor(x, y);
      if (pixel.alpha() >= 160) {
        red += pixel.red();
        green += pixel.green();
        blue += pixel.blue();
        ++count;
      }
    }
  }
  CHECK(count > 0);
  if (count == 0) {
    return {};
  }
  return QColor(static_cast<int>(red / count), static_cast<int>(green / count), static_cast<int>(blue / count));
}

[[nodiscard]] bool same_color(const QColor& first, const QColor& second) {
  return std::abs(first.red() - second.red()) <= 4 && std::abs(first.green() - second.green()) <= 4 &&
         std::abs(first.blue() - second.blue()) <= 4;
}

[[nodiscard]] bool same_shape(const QImage& first, const QImage& second) {
  if (first.size() != second.size()) {
    return false;
  }
  for (int y = 0; y < first.height(); ++y) {
    for (int x = 0; x < first.width(); ++x) {
      if ((first.pixelColor(x, y).alpha() > 96) != (second.pixelColor(x, y).alpha() > 96)) {
        return false;
      }
    }
  }
  return true;
}

[[nodiscard]] QString props_hidden_line() {
  return QStringLiteral("\nThe folder \"Props\" is hidden, so this layer does not show.");
}

// local-085: inside a hidden folder an eye keeps its own state and its shape, takes the hidden
// eye's tint, stays a working button and names the folder in its tooltip, at every depth;
// showing the folder takes all of that away again.
void ui_layer_eye_dims_inside_a_hidden_folder() {
  ColorSchemeRestorer restore_scheme;
  ColorSchemeRestorer::apply(patchy::ui::ColorSchemePreference::Dark);
  patchy::Document document(160, 120, patchy::PixelFormat::rgb8());
  const auto ids = build_hidden_folder_document(document);
  auto&& [window, canvas] = ShownWindowFixture{};
  window.add_document_session(std::move(document), QStringLiteral("Hidden Folder"));
  QApplication::processEvents();
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  if (layer_list == nullptr) {
    return;
  }
  auto& doc = patchy::ui::MainWindowTestAccess::document(window);
  const auto& palette = patchy::ui::theme();

  // Outside the folder, and the hidden folder's own eye: as ever.
  for (const char* name : {"Title", "Paper", "Props"}) {
    auto* eye = row_eye(*layer_list, name);
    CHECK(eye != nullptr && !eye_dimmed(eye));
    CHECK(eye != nullptr && !eye->toolTip().contains(QStringLiteral("is hidden, so")));
  }
  auto* title_eye = row_eye(*layer_list, "Title");
  auto* props_eye = row_eye(*layer_list, "Props");
  if (title_eye == nullptr || props_eye == nullptr) {
    return;
  }
  const auto open_shape = eye_icon_image(*title_eye);
  const auto closed_shape = eye_icon_image(*props_eye);
  CHECK(same_color(icon_ink(open_shape), palette.layer_eye_on));
  CHECK(same_color(icon_ink(closed_shape), palette.layer_eye_off));
  CHECK(!same_shape(open_shape, closed_shape));

  // Inside it, one and two levels down: dimmed, enabled, own state and shape kept.
  struct Expected {
    const char* name;
    bool on;
  };
  for (const auto& [name, on] : {Expected{"Lamp", true}, Expected{"Chair", false}, Expected{"Shelf", true},
                                 Expected{"Books", true}}) {
    auto* eye = row_eye(*layer_list, name);
    if (eye == nullptr) {
      continue;
    }
    CHECK(eye_dimmed(eye));
    CHECK(eye->isEnabled());
    CHECK(eye->isChecked() == on);
    CHECK(eye->toolTip().endsWith(props_hidden_line()));
    const auto image = eye_icon_image(*eye);
    CHECK(same_shape(image, on ? open_shape : closed_shape));
    CHECK(same_color(icon_ink(image), palette.layer_eye_off));
  }

  // The tooltip names the nearest hidden folder: with Shelf hidden too, Books names Shelf.
  click_row_eye(*layer_list, "Shelf");
  CHECK(!layer_shows(doc, ids.shelf));
  if (auto* eye = row_eye(*layer_list, "Books"); eye != nullptr) {
    CHECK(eye_dimmed(eye));
    CHECK(eye->toolTip().endsWith(QStringLiteral("\nThe folder \"Shelf\" is hidden, so this layer does not show.")));
  }
  if (auto* eye = row_eye(*layer_list, "Shelf"); eye != nullptr) {
    CHECK(eye_dimmed(eye) && !eye->isChecked());
    CHECK(eye->toolTip().endsWith(props_hidden_line()));
  }
  click_row_eye(*layer_list, "Shelf");
  CHECK(layer_shows(doc, ids.shelf));

  // Showing the folder: its rows are rebuilt with plain eyes.
  click_row_eye(*layer_list, "Props");
  CHECK(layer_shows(doc, ids.props));
  for (const auto& [name, on] : {Expected{"Lamp", true}, Expected{"Chair", false}, Expected{"Shelf", true},
                                 Expected{"Books", true}}) {
    auto* eye = row_eye(*layer_list, name);
    if (eye == nullptr) {
      continue;
    }
    CHECK(!eye_dimmed(eye));
    CHECK(eye->isEnabled());
    CHECK(eye->isChecked() == on);
    CHECK(!eye->toolTip().contains(QStringLiteral("is hidden, so")));
    CHECK(same_color(icon_ink(eye_icon_image(*eye)), on ? palette.layer_eye_on : palette.layer_eye_off));
  }

  // And hiding it again dims them again.
  click_row_eye(*layer_list, "Props");
  CHECK(!layer_shows(doc, ids.props));
  CHECK(eye_dimmed(row_eye(*layer_list, "Lamp")));
  CHECK(eye_dimmed(row_eye(*layer_list, "Books")));
}

// local-085: turning an eye on inside a hidden folder changes nothing on the canvas, so the
// status bar says which folder to show. One press-drag says it once and keeps it up, also
// when the drag goes on over rows outside the folder.
void ui_layer_eye_shown_inside_a_hidden_folder_says_so() {
  patchy::Document document(160, 120, patchy::PixelFormat::rgb8());
  const auto ids = build_hidden_folder_document(document);
  document.find_layer(ids.lamp)->set_visible(false);
  document.find_layer(ids.paper)->set_visible(false);
  auto&& [window, canvas] = ShownWindowFixture{};
  // Room for all seven rows: a sweep only crosses rows that are in view.
  patchy::ui::MainWindowTestAccess::panel_column(window)->set_panel_expanded(QStringLiteral("colorDock"), false);
  window.add_document_session(std::move(document), QStringLiteral("Hidden Folder Message"));
  QApplication::processEvents();
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  if (layer_list == nullptr) {
    return;
  }
  auto& doc = patchy::ui::MainWindowTestAccess::document(window);
  const auto hint = QStringLiteral("Folder \"Props\" is hidden. Show it to see this layer.");
  const auto row_name_enabled = [&](const char* name) {
    auto* row = layer_list->itemWidget(require_layer_item(*layer_list, QString::fromLatin1(name)));
    auto* label = row != nullptr ? row->findChild<QLabel*>(QStringLiteral("layerRowName")) : nullptr;
    CHECK(label != nullptr);
    return label != nullptr && label->isEnabled();
  };

  // A click: the layer's own switch goes on, the eye stays dimmed and the row stays greyed.
  click_row_eye(*layer_list, "Chair");
  CHECK(layer_shows(doc, ids.chair));
  CHECK(window.statusBar()->currentMessage() == hint);
  if (auto* eye = row_eye(*layer_list, "Chair"); eye != nullptr) {
    CHECK(eye_dimmed(eye) && eye->isChecked());
  }
  CHECK(!row_name_enabled("Chair"));
  // Turning it off again is the plain message.
  click_row_eye(*layer_list, "Chair");
  CHECK(!layer_shows(doc, ids.chair));
  CHECK(window.statusBar()->currentMessage() == QStringLiteral("Layer hidden"));

  // A sweep from Chair down over Lamp (same hidden folder) to Paper (outside it): all three
  // go on, and the folder message outlasts Paper's "Layer shown".
  auto* viewport = layer_list->viewport();
  layer_list->scrollToBottom();
  QApplication::processEvents();
  for (const char* name : {"Chair", "Lamp", "Paper"}) {
    CHECK(viewport->rect().contains(
        layer_list->visualItemRect(require_layer_item(*layer_list, QString::fromLatin1(name))).center()));
  }
  auto* chair_eye = row_eye(*layer_list, "Chair");
  if (chair_eye == nullptr) {
    return;
  }
  const auto center = chair_eye->rect().center();
  const auto column_x = viewport->mapFromGlobal(chair_eye->mapToGlobal(center)).x();
  send_mouse(*chair_eye, QEvent::MouseButtonPress, center, Qt::LeftButton, Qt::LeftButton);
  QApplication::processEvents();
  QApplication::processEvents();
  QPoint last;
  for (const char* name : {"Lamp", "Paper"}) {
    last = QPoint(column_x, layer_list->visualItemRect(require_layer_item(*layer_list, QString::fromLatin1(name)))
                                .center()
                                .y());
    send_mouse(*viewport, QEvent::MouseMove, last, Qt::NoButton, Qt::LeftButton);
    QApplication::processEvents();
    QApplication::processEvents();
  }
  send_mouse(*viewport, QEvent::MouseButtonRelease, last, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(layer_shows(doc, ids.chair));
  CHECK(layer_shows(doc, ids.lamp));
  CHECK(layer_shows(doc, ids.paper));
  CHECK(!layer_shows(doc, ids.props));
  CHECK(window.statusBar()->currentMessage() == hint);
  CHECK(row_name_enabled("Paper"));
  CHECK(!row_name_enabled("Lamp"));

  // The next gesture starts clean.
  click_row_eye(*layer_list, "Title");
  CHECK(!layer_shows(doc, ids.title));
  CHECK(window.statusBar()->currentMessage() == QStringLiteral("Layer hidden"));

  // With the folder shown there is nothing to say.
  click_row_eye(*layer_list, "Props");
  click_row_eye(*layer_list, "Chair");
  click_row_eye(*layer_list, "Chair");
  CHECK(layer_shows(doc, ids.chair));
  CHECK(window.statusBar()->currentMessage() == QStringLiteral("Layer shown"));
}

// local-085: the dimmed open eye must not pass for a showing layer's eye in any scheme or
// bundled theme. On the row's background its contrast is at most a third of the plain eye's,
// and it still shows on a plain and on a selected row.
void ui_layer_eye_dimmed_reads_apart_from_plain_in_every_theme() {
  ColorSchemeRestorer restore_scheme;
  std::vector<ShotTheme> themes{{"dark", patchy::ui::ColorSchemePreference::Dark, nullptr},
                                {"light", patchy::ui::ColorSchemePreference::Light, nullptr}};
  const auto bundled = patchy::ui::bundled_theme_file_names();
  CHECK(bundled.size() >= 8);
  std::vector<QByteArray> bundled_names;
  bundled_names.reserve(static_cast<std::size_t>(bundled.size()));
  for (const auto& name : bundled) {
    bundled_names.push_back(name.toLatin1());
  }
  for (const auto& name : bundled_names) {
    themes.push_back({name.constData(), patchy::ui::ColorSchemePreference::Dark, name.constData()});
  }
  for (const auto& shot_theme : themes) {
    apply_shot_theme(shot_theme);
    patchy::Document document(160, 120, patchy::PixelFormat::rgb8());
    (void)build_hidden_folder_document(document);
    auto&& [window, canvas] = ShownWindowFixture{};
    window.add_document_session(std::move(document), QStringLiteral("Hidden Folder Themes"));
    QApplication::processEvents();
    auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
    CHECK(layer_list != nullptr);
    if (layer_list == nullptr) {
      continue;
    }
    auto* plain_eye = row_eye(*layer_list, "Title");
    auto* dimmed_eye = row_eye(*layer_list, "Lamp");
    if (plain_eye == nullptr || dimmed_eye == nullptr) {
      continue;
    }
    CHECK(eye_dimmed(dimmed_eye) && dimmed_eye->isChecked() && plain_eye->isChecked());
    const auto plain_image = eye_icon_image(*plain_eye);
    const auto dimmed_image = eye_icon_image(*dimmed_eye);
    CHECK(same_shape(plain_image, dimmed_image));
    const auto& palette = patchy::ui::theme();
    const double plain = contrast_ratio(icon_ink(plain_image), palette.layer_row_bg);
    const double dimmed = contrast_ratio(icon_ink(dimmed_image), palette.layer_row_bg);
    const double dimmed_selected = contrast_ratio(icon_ink(dimmed_image), palette.layer_row_selected_bg);
    const bool ok = plain / dimmed >= 2.9 && dimmed >= 1.75 && dimmed_selected >= 1.45;
    if (!ok) {
      fprintf(stderr, "  %s: plain %.2f, dimmed %.2f (want >= 1.75), plain/dimmed %.2f (want >= 2.9), "
                      "dimmed on a selected row %.2f (want >= 1.45)\n",
              shot_theme.label, plain, dimmed, plain / dimmed, dimmed_selected);
    }
    CHECK(ok);
  }
  patchy::ui::ThemeManager::instance().clear_custom_theme(/*persist=*/false);
}

// Card pictures (artifacts local085_*): a hidden folder's rows in Dark and Light at 100% and
// 200%, the same rows with one of them selected, the tooltip of an eye in the folder, and the
// status bar after that eye is turned on.
void ui_layer_eye_local_085_shots() {
  ColorSchemeRestorer restore_scheme;
  for (const auto& shot_theme : {kShotThemes[0], kShotThemes[1]}) {
    apply_shot_theme(shot_theme);
    const std::string prefix = std::string("local085_") + shot_theme.label;
    patchy::Document document(160, 120, patchy::PixelFormat::rgb8());
    (void)build_hidden_folder_document(document);
    auto&& [window, canvas] = ShownWindowFixture{};
    patchy::ui::MainWindowTestAccess::panel_column(window)->set_panel_expanded(QStringLiteral("colorDock"), false);
    window.add_document_session(std::move(document), QStringLiteral("Hidden Folder"));
    QApplication::processEvents();
    auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
    CHECK(layer_list != nullptr);
    if (layer_list == nullptr) {
      continue;
    }
    const auto rows_rect = [&] {
      QRect rect;
      for (int row = 0; row < layer_list->count(); ++row) {
        rect = rect.united(layer_list->visualItemRect(layer_list->item(row)));
      }
      rect.setWidth(std::min(rect.width(), 250));
      return QRect(layer_list->viewport()->mapTo(layer_list, rect.topLeft()), rect.size()).adjusted(-2, -2, 2, 2);
    };
    const auto select = [&](const char* name) {
      auto* item = require_layer_item(*layer_list, QString::fromLatin1(name));
      layer_list->clearSelection();
      layer_list->setCurrentItem(item);
      item->setSelected(true);
      QApplication::processEvents();
    };
    select("Title");
    save_region_shots(prefix + "_rows", *layer_list, rows_rect());
    select("Lamp");
    save_region_shots(prefix + "_rows_child_selected", *layer_list, rows_rect());
    select("Title");

    // The tooltip of Lamp's eye, as Qt shows it.
    if (auto* eye = row_eye(*layer_list, "Lamp"); eye != nullptr) {
      QToolTip::showText(eye->mapToGlobal(QPoint(4, eye->height())), eye->toolTip(), eye);
      QApplication::processEvents();
      QImage tip;
      for (auto* top : QApplication::topLevelWidgets()) {
        if (top->inherits("QTipLabel") && top->isVisible()) {
          tip = top->grab().toImage();
        }
      }
      QToolTip::hideText();
      QApplication::processEvents();
      CHECK(!tip.isNull());
      if (!tip.isNull()) {
        save_image_artifact(prefix + "_tooltip", tip);
      }
    }

    // Chair's eye turned on inside the hidden folder: the rows and what the status bar says.
    click_row_eye(*layer_list, "Chair");
    save_region_shots(prefix + "_rows_after_click", *layer_list, rows_rect());
    if (auto* status = window.statusBar(); status != nullptr) {
      save_widget_artifact(prefix + "_status_after_click", *status);
    }
  }
  patchy::ui::ThemeManager::instance().clear_custom_theme(/*persist=*/false);
}

}  // namespace

std::vector<patchy::test::TestCase> layer_eye_icon_tests() {
  return {
      {"ui_layer_eye_hidden_reads_weaker_in_every_theme", ui_layer_eye_hidden_reads_weaker_in_every_theme},
      {"ui_layer_eye_icons_read_as_open_and_closed", ui_layer_eye_icons_read_as_open_and_closed},
      {"ui_layer_eye_fills_its_button", ui_layer_eye_fills_its_button},
      {"ui_layer_eye_issue_715_shots", ui_layer_eye_issue_715_shots},
      {"ui_layer_eye_dims_inside_a_hidden_folder", ui_layer_eye_dims_inside_a_hidden_folder},
      {"ui_layer_eye_shown_inside_a_hidden_folder_says_so", ui_layer_eye_shown_inside_a_hidden_folder_says_so},
      {"ui_layer_eye_dimmed_reads_apart_from_plain_in_every_theme",
       ui_layer_eye_dimmed_reads_apart_from_plain_in_every_theme},
      {"ui_layer_eye_local_085_shots", ui_layer_eye_local_085_shots},
  };
}
