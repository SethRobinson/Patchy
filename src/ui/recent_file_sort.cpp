#include "ui/recent_file_sort.hpp"

#include "ui/document_order_list.hpp"

#include <QCollator>
#include <QCoreApplication>
#include <QFileInfo>
#include <QLocale>

#include <algorithm>
#include <cstddef>
#include <numeric>
#include <vector>

namespace patchy::ui {

QString recent_file_sort_key_token(RecentFileSortKey key) {
  switch (key) {
    case RecentFileSortKey::Name:
      return QStringLiteral("name");
    case RecentFileSortKey::Type:
      return QStringLiteral("type");
    case RecentFileSortKey::FileSize:
      return QStringLiteral("size");
    case RecentFileSortKey::Recent:
      break;
  }
  return QStringLiteral("recent");
}

std::optional<RecentFileSortKey> recent_file_sort_key_from_token(const QString& token) {
  for (const auto key : {RecentFileSortKey::Recent, RecentFileSortKey::Name, RecentFileSortKey::Type,
                         RecentFileSortKey::FileSize}) {
    if (token == recent_file_sort_key_token(key)) {
      return key;
    }
  }
  return std::nullopt;
}

QString recent_file_size_badge_text(qint64 bytes) {
  if (bytes < 0) {
    return {};
  }
  // The unit texts are the Home Screen's (patchy::ui::StartPanel), where the badge is shown.
  const char* units[] = {QT_TRANSLATE_NOOP("patchy::ui::StartPanel", "%1 B"),
                         QT_TRANSLATE_NOOP("patchy::ui::StartPanel", "%1 KB"),
                         QT_TRANSLATE_NOOP("patchy::ui::StartPanel", "%1 MB"),
                         QT_TRANSLATE_NOOP("patchy::ui::StartPanel", "%1 GB"),
                         QT_TRANSLATE_NOOP("patchy::ui::StartPanel", "%1 TB")};
  constexpr int kLast = 4;
  QLocale locale;
  locale.setNumberOptions(QLocale::OmitGroupSeparator);
  if (bytes < 1024) {
    return QCoreApplication::translate("patchy::ui::StartPanel", units[0]).arg(locale.toString(bytes));
  }
  double value = static_cast<double>(bytes);
  int unit = 0;
  while (value >= 1024.0 && unit < kLast) {
    value /= 1024.0;
    ++unit;
  }
  int decimals = value < 9.95 ? 1 : 0;
  if (decimals == 0 && value >= 1023.5 && unit < kLast) {
    // "1024 KB" reads as the next unit.
    value /= 1024.0;
    ++unit;
    decimals = 1;
  }
  return QCoreApplication::translate("patchy::ui::StartPanel", units[unit])
      .arg(locale.toString(value, 'f', decimals));
}

QString recent_file_badge_text(RecentFileSortKey key, const QString& path, qint64 size) {
  switch (key) {
    case RecentFileSortKey::FileSize:
      return recent_file_size_badge_text(size);
    case RecentFileSortKey::Type:
      return QFileInfo(path).suffix().toUpper();
    case RecentFileSortKey::Recent:
    case RecentFileSortKey::Name:
      break;
  }
  return {};
}

QStringList sorted_recent_paths(const QStringList& newest_first, RecentFileSortKey key, bool reversed,
                                const QHash<QString, qint64>& sizes) {
  if (key == RecentFileSortKey::Recent) {
    if (!reversed) {
      return newest_first;
    }
    QStringList oldest_first(newest_first.crbegin(), newest_first.crend());
    return oldest_first;
  }
  const auto count = static_cast<std::size_t>(newest_first.size());
  std::vector<int> order(count);
  std::iota(order.begin(), order.end(), 0);
  QStringList result;
  result.reserve(newest_first.size());

  if (key == RecentFileSortKey::FileSize) {
    // Known sizes first, in the chosen direction; then every unknown one, newest first.
    std::vector<int> unknown;
    std::vector<std::pair<qint64, int>> known;
    for (const int index : order) {
      const auto found = sizes.constFind(newest_first[index]);
      if (found == sizes.cend() || found.value() < 0) {
        unknown.push_back(index);
      } else {
        known.emplace_back(found.value(), index);
      }
    }
    std::stable_sort(known.begin(), known.end(), [reversed](const auto& a, const auto& b) {
      return reversed ? a.first < b.first : a.first > b.first;
    });
    for (const auto& entry : known) {
      result << newest_first[entry.second];
    }
    for (const int index : unknown) {
      result << newest_first[index];
    }
    return result;
  }

  // Name and Type: the file name (and for Type its extension first), without case and in
  // natural order. The path's text alone: a QFileInfo built from a string does not stat.
  std::vector<QString> names(count);
  std::vector<QString> extensions(count);
  for (std::size_t index = 0; index < count; ++index) {
    const QFileInfo info(newest_first[static_cast<qsizetype>(index)]);
    names[index] = info.fileName();
    if (key == RecentFileSortKey::Type) {
      extensions[index] = info.suffix();
    }
  }
  const auto collator = natural_name_collator();
  const auto compare = [&](int a, int b) {
    const auto ua = static_cast<std::size_t>(a);
    const auto ub = static_cast<std::size_t>(b);
    if (key == RecentFileSortKey::Type) {
      if (const int by_extension = collator.compare(extensions[ua], extensions[ub]); by_extension != 0) {
        return by_extension;
      }
    }
    return collator.compare(names[ua], names[ub]);
  };
  std::stable_sort(order.begin(), order.end(),
                   [&](int a, int b) { return reversed ? compare(b, a) < 0 : compare(a, b) < 0; });
  for (const int index : order) {
    result << newest_first[index];
  }
  return result;
}

}  // namespace patchy::ui
