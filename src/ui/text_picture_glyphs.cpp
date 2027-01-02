#include "ui/text_picture_glyphs.hpp"

#include <QFont>
#include <QGlyphRun>
#include <QHash>
#include <QImage>
#include <QMutex>
#include <QMutexLocker>
#include <QPainter>
#include <QPainterPath>
#include <QTextBlock>
#include <QTextBoundaryFinder>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextFragment>
#include <QTextLayout>
#include <QTextOption>

#include <algorithm>
#include <cmath>
#include <vector>

namespace patchy::ui {

namespace {

// DirectWrite draws none larger than about 500 px.
constexpr int kLargestPictureSize = 400;
// The size ink and advances are read at.
constexpr int kMeasuringSize = 256;

QString face_name(const QRawFont& font) { return font.familyName() + QLatin1Char('\n') + font.styleName(); }

// `font` at `size` pixels. Made from the family: Qt's DirectWrite engine forgets that a face has colours
// when a raw font is only given another size.
QRawFont font_at_size(const QRawFont& font, int size) {
  QFont wanted(font.familyName());
  if (!font.styleName().isEmpty()) {
    wanted.setStyleName(font.styleName());
  }
  wanted.setPixelSize(size);
  auto found = QRawFont::fromFont(wanted);
  if (found.isValid() && found.fontTable("head") == font.fontTable("head")) {
    return found;
  }
  found = font;
  found.setPixelSize(size);
  return found;
}

struct Picture {
  QImage image;    // premultiplied
  QPoint origin;   // the glyph's, in the image
};

Picture glyph_picture(const QRawFont& font, quint32 glyph, int size, const QColor& color) {
  const auto sized = font_at_size(font, size);
  const auto box = sized.boundingRect(glyph).united(sized.pathForGlyph(glyph).boundingRect());
  if (box.isEmpty()) {
    return {};
  }
  // A picture may reach past the box its face gives.
  const int room = std::max(2, size / 8);
  const auto limit = QRect(-2 * size, -2 * size, 5 * size, 4 * size);
  const auto place = box.toAlignedRect().adjusted(-room, -room, room, room).intersected(limit);
  Picture picture;
  picture.image = QImage(place.size(), QImage::Format_ARGB32_Premultiplied);
  picture.image.fill(Qt::transparent);
  picture.origin = -place.topLeft();
  QGlyphRun run;
  run.setRawFont(sized);
  run.setGlyphIndexes({glyph});
  run.setPositions({QPointF(0.0, 0.0)});
  QPainter painter(&picture.image);
  painter.setRenderHint(QPainter::TextAntialiasing);
  painter.setPen(color);
  painter.drawGlyphRun(QPointF(picture.origin), run);
  return picture;
}

// The ink of a picture around its origin. A half covered pixel at the rim counts as half of one.
QRectF picture_ink(const Picture& picture) {
  const auto& image = picture.image;
  std::vector<int> columns(static_cast<std::size_t>(image.width()), 0);
  std::vector<int> rows(static_cast<std::size_t>(image.height()), 0);
  for (int y = 0; y < image.height(); ++y) {
    const auto* line = reinterpret_cast<const QRgb*>(image.constScanLine(y));
    for (int x = 0; x < image.width(); ++x) {
      const int alpha = qAlpha(line[x]);
      columns[static_cast<std::size_t>(x)] = std::max(columns[static_cast<std::size_t>(x)], alpha);
      rows[static_cast<std::size_t>(y)] = std::max(rows[static_cast<std::size_t>(y)], alpha);
    }
  }
  const auto first = [](const auto& begin, const auto& end) {
    const auto at = std::find_if(begin, end, [](int alpha) { return alpha > 8; });
    return at == end ? -1.0 : static_cast<double>(at - begin) + 1.0 - *at / 255.0;
  };
  const double left = first(columns.begin(), columns.end());
  const double top = first(rows.begin(), rows.end());
  if (left < 0.0 || top < 0.0) {
    return {};
  }
  const double right = image.width() - first(columns.rbegin(), columns.rend());
  const double bottom = image.height() - first(rows.rbegin(), rows.rend());
  return QRectF(QPointF(left, top), QPointF(right, bottom)).translated(-QPointF(picture.origin));
}

}  // namespace

bool font_draws_pictures(const QRawFont& font) {
  if (!font.isValid()) {
    return false;
  }
  static QHash<QString, bool> cache;
  static QMutex cache_mutex;
  const auto key = face_name(font);
  {
    QMutexLocker lock(&cache_mutex);
    if (const auto found = cache.constFind(key); found != cache.constEnd()) {
      return *found;
    }
  }
  bool pictures = false;
  for (const char* table : {"COLR", "CBDT", "sbix", "SVG "}) {
    pictures = pictures || !font.fontTable(table).isEmpty();
  }
  QMutexLocker lock(&cache_mutex);
  cache.insert(key, pictures);
  return pictures;
}

namespace {

// The same of the face a text format names, which its letters need not come from.
bool font_family_draws_pictures(const QFont& font) {
  static QHash<QString, bool> cache;
  static QMutex cache_mutex;
  const auto key = font.families().join(QLatin1Char('\n')) + QLatin1Char('\n') + font.styleName();
  {
    QMutexLocker lock(&cache_mutex);
    if (const auto found = cache.constFind(key); found != cache.constEnd()) {
      return *found;
    }
  }
  const bool pictures = font_draws_pictures(QRawFont::fromFont(font));
  QMutexLocker lock(&cache_mutex);
  cache.insert(key, pictures);
  return pictures;
}

}  // namespace

QRectF picture_glyph_ink(const QRawFont& font, quint32 glyph) {
  static QHash<QString, QRectF> cache;  // for a size of one pixel
  static QMutex cache_mutex;
  const auto key = face_name(font) + QLatin1Char('\n') + QString::number(glyph);
  const auto scaled = [&font](const QRectF& ink) {
    const auto size = font.pixelSize();
    return ink.isNull() ? QRectF() : QRectF(ink.left() * size, ink.top() * size, ink.width() * size, ink.height() * size);
  };
  {
    QMutexLocker lock(&cache_mutex);
    if (const auto found = cache.constFind(key); found != cache.constEnd()) {
      return scaled(*found);
    }
  }
  auto ink = picture_ink(glyph_picture(font, glyph, kMeasuringSize, Qt::black));  // color-literal-ok: only its alpha is read
  constexpr double kPixel = 1.0 / kMeasuringSize;
  ink = ink.isNull() ? QRectF() : QRectF(ink.left() * kPixel, ink.top() * kPixel, ink.width() * kPixel, ink.height() * kPixel);
  QMutexLocker lock(&cache_mutex);
  cache.insert(key, ink);
  return scaled(ink);
}

void draw_picture_glyph(QPainter& painter, const QPointF& origin, const QRawFont& font, quint32 glyph,
                        const QColor& color) {
  if (picture_glyph_ink(font, glyph).isNull()) {
    return;
  }
  // Twice as large as it is seen, so that it keeps its edges wherever between two pixels it stands.
  const double seen = font.pixelSize() * std::sqrt(std::abs(painter.worldTransform().determinant()));
  if (!std::isfinite(seen) || !(seen > 0.0)) {
    return;
  }
  const int size = static_cast<int>(std::clamp(std::ceil(seen * 2.0), 1.0, static_cast<double>(kLargestPictureSize)));
  const auto picture = glyph_picture(font, glyph, size, color);
  const double scale = font.pixelSize() / size;
  painter.save();
  painter.setRenderHint(QPainter::SmoothPixmapTransform);
  painter.drawImage(QRectF(origin - QPointF(picture.origin) * scale, QSizeF(picture.image.size()) * scale), picture.image);
  painter.restore();
}

void correct_picture_glyph_advances(QTextDocument& document) {
  struct Correction {
    int position{0};
    int length{0};
    double spacing{0.0};
  };
  std::vector<Correction> corrections;
  for (auto block = document.begin(); block.isValid(); block = block.next()) {
    for (auto it = block.begin(); !it.atEnd(); ++it) {
      const auto fragment = it.fragment();
      const auto text = fragment.text();
      const auto text_font = fragment.charFormat().font();
      // The pictures start after the letters, the keycaps (a digit and two signs) too.
      if (std::none_of(text.begin(), text.end(), [](QChar ch) { return ch.unicode() >= 0x2000; }) &&
          !font_family_draws_pictures(text_font)) {
        continue;
      }
      const auto runs_of = [&text_font](const QString& letters) {
        QTextLayout layout(letters, text_font);
        QTextOption option;
        option.setWrapMode(QTextOption::NoWrap);
        layout.setTextOption(option);
        layout.beginLayout();
        if (auto line = layout.createLine(); line.isValid()) {
          line.setLineWidth(1.0e7);
        }
        layout.endLayout();
        return layout.glyphRuns();
      };
      const auto draws_pictures = [](const QGlyphRun& run) { return font_draws_pictures(run.rawFont()); };
      const auto all_runs = runs_of(text);
      if (std::none_of(all_runs.begin(), all_runs.end(), draws_pictures)) {
        continue;
      }
      QTextBoundaryFinder letters(QTextBoundaryFinder::Grapheme, text);
      for (qsizetype start = 0, end = letters.toNextBoundary(); end > start; start = end, end = letters.toNextBoundary()) {
        double missing = 0.0;
        for (const auto& run : runs_of(text.mid(start, end - start))) {
          if (!draws_pictures(run)) {
            continue;
          }
          const auto font = run.rawFont();
          const auto indexes = run.glyphIndexes();
          const auto given = font.advancesForGlyphIndexes(indexes, QRawFont::UseDesignMetrics);
          const auto right = font_at_size(font, kMeasuringSize).advancesForGlyphIndexes(indexes, QRawFont::UseDesignMetrics);
          for (qsizetype index = 0; index < std::min(given.size(), right.size()); ++index) {
            missing += right[index].x() * font.pixelSize() / kMeasuringSize - given[index].x();
          }
        }
        if (std::abs(missing) > 512.0) {
          corrections.push_back({fragment.position() + static_cast<int>(start), static_cast<int>(end - start),
                                 1024.0 * std::round(missing / 1024.0)});
        }
      }
    }
  }
  for (const auto& correction : corrections) {
    QTextCursor cursor(&document);
    cursor.setPosition(correction.position);
    cursor.setPosition(correction.position + correction.length, QTextCursor::KeepAnchor);
    auto format = cursor.charFormat();
    const auto font = format.font();
    const double spacing = font.letterSpacingType() == QFont::AbsoluteSpacing ? font.letterSpacing() : 0.0;
    format.setFontLetterSpacingType(QFont::AbsoluteSpacing);
    format.setFontLetterSpacing(spacing + correction.spacing);
    cursor.setCharFormat(format);
  }
}

}  // namespace patchy::ui
