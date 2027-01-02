#include "ui/text_style_list.hpp"

#include "ui/text_font_service.hpp"

#include <QComboBox>
#include <QCoreApplication>
#include <QFont>
#include <QFontDatabase>
#include <QStringList>

#include <algorithm>

namespace patchy::ui {

namespace {

QString regular_name() { return QCoreApplication::translate("patchy::ui::MainWindow", "Regular"); }

}  // namespace

void fill_text_style_list(QComboBox& combo, const QString& family, const QString& preferred, bool fallback_bold,
                          bool fallback_italic) {
  // Each row previews its own face, the way Photoshop renders its style list.
  const auto query_family = text_style_query_family(family);
  const auto db_styles = QFontDatabase::styles(query_family);
  const auto ui_point_size = combo.font().pointSize();
  const auto style_item_font = [&](const QString& style) {
    QFont item_font(query_family);
    if (ui_point_size > 0) {
      item_font.setPointSize(ui_point_size);
    }
    const auto flags = text_style_flags_for_style(family, style);
    item_font.setBold(flags.bold);
    item_font.setItalic(flags.italic);
    for (const auto& available : db_styles) {
      if (available.compare(style, Qt::CaseInsensitive) == 0) {
        item_font.setStyleName(available);
        break;
      }
    }
    return item_font;
  };
  // Regular is the face every family has and the one nothing needs to record, so it is the
  // empty style everywhere below the UI; only the picker spells it out. It sits at its weight in
  // Photoshop's order (available_text_family_styles), not on top (issue 649); a family that
  // lists no Regular or Normal face still gets the row, sorted in at weight 400.
  const auto is_regular_key = [](const QString& style) {
    const auto key = style.trimmed().toCaseFolded();
    return key.isEmpty() || key == QStringLiteral("regular") || key == QStringLiteral("normal");
  };
  auto styles = available_text_family_styles(family);
  if (std::none_of(styles.cbegin(), styles.cend(), is_regular_key)) {
    styles.append(QStringLiteral("Regular"));
    styles = order_text_family_styles(family, styles);
  }
  bool regular_added = false;
  for (const auto& style : styles) {
    if (is_regular_key(style)) {
      if (regular_added) {
        continue;  // Regular and Normal both name the one empty style
      }
      regular_added = true;
      combo.addItem(regular_name(), QString());
      combo.setItemData(combo.count() - 1, style_item_font(QStringLiteral("Regular")),
                                     Qt::FontRole);
      continue;
    }
    combo.addItem(style, style);
    combo.setItemData(combo.count() - 1, style_item_font(style), Qt::FontRole);
  }
  // Prefer the requested face, then the one the caller's bold/italic flags describe, then the
  // flags-equivalent of the requested face (a family switch keeps Bold when the new family has
  // no face by the old family's spelling), then Regular.
  const auto preferred_flags = text_style_flags_for_name(preferred);
  const QStringList candidates{preferred.trimmed(),
                               real_face_style_name(family, fallback_bold, fallback_italic),
                               real_face_style_name(family, preferred_flags.bold, preferred_flags.italic)};
  for (const auto& candidate : candidates) {
    if (candidate.isEmpty()) {
      continue;
    }
    for (int index = 0; index < combo.count(); ++index) {
      if (combo.itemData(index).toString().compare(candidate, Qt::CaseInsensitive) == 0) {
        combo.setCurrentIndex(index);
        return;
      }
    }
  }
  for (int index = 0; index < combo.count(); ++index) {
    if (combo.itemData(index).toString().isEmpty()) {
      combo.setCurrentIndex(index);  // Regular, wherever its weight put it
      return;
    }
  }
  combo.setCurrentIndex(0);
}

void retranslate_text_style_list(QComboBox& combo) {
  // Regular is the one translated row, and the one with no style name. It sits at its weight in
  // the list, so it can be any row.
  for (int index = 0; index < combo.count(); ++index) {
    if (combo.itemData(index).toString().isEmpty()) {
      combo.setItemText(index, regular_name());
    }
  }
}

}  // namespace patchy::ui
