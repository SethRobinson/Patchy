#include "ui/text_picture_glyphs.hpp"

#include "ui/text_layout.hpp"

#include <QCache>
#include <QFont>
#include <QGlyphRun>
#include <QHash>
#include <QImage>
#include <QMutex>
#include <QMutexLocker>
#include <QPaintEngine>
#include <QPainter>
#include <QPainterPath>
#include <QTextBlock>
#include <QTextBoundaryFinder>
#include <QTextCharFormat>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextFragment>
#include <QTextLayout>
#include <QTextOption>

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace patchy::ui {

namespace {

// The size every engine draws pictures at, and the largest Patchy asks one for.
constexpr int kSafePictureSize = 400;
constexpr int kLargestPictureSize = 1024;
// The size ink is read at.
constexpr int kMeasuringSize = 256;
// No picture is four times as wide as it is high, so none of this size reaches the 512 px at which an
// advance is cut off.
constexpr int kSafeAdvanceSize = 128;

// What a face's tables say about its pictures.
struct PictureFace {
  bool outlines{false};
  // COLR version 0: flat coloured glyph outlines on top of each other.
  QByteArray layered_glyphs;  // glyph, first layer, layer count; sorted by glyph
  QByteArray layers;          // glyph, palette entry
  std::vector<QRgb> palette;
  // COLR version 1: gradients, which only an engine draws. Sorted.
  std::vector<quint16> painted_glyphs;
};

quint32 read_u16(const QByteArray& bytes, qsizetype at) {
  return at < 0 || at + 2 > bytes.size()
             ? 0U
             : (static_cast<quint32>(static_cast<uchar>(bytes[at])) << 8U) | static_cast<uchar>(bytes[at + 1]);
}

quint32 read_u32(const QByteArray& bytes, qsizetype at) { return (read_u16(bytes, at) << 16U) | read_u16(bytes, at + 2); }

// Names the face, with the slant and the weight an engine gives to one that has neither. Two of one name can be
// there at once: a system's Noto Color Emoji and a downloaded one.
// Empty for a font without tables (Qt's box engine, whose family name must not be asked for).
QString face_key(const QRawFont& font) {
  const auto head = font.isValid() ? font.fontTable("head") : QByteArray();
  if (head.size() < 12) {
    return {};
  }
  return font.familyName() + QLatin1Char('\n') + font.styleName() + QLatin1Char('\n') +
         QString::number(read_u32(head, 8), 16) + QStringLiteral(" %1 %2").arg(static_cast<int>(font.style())).arg(font.weight());
}

std::shared_ptr<const PictureFace> read_picture_face(const QRawFont& font) {
  const auto colr = font.fontTable("COLR");
  if (colr.isEmpty() && font.fontTable("CBDT").isEmpty() && font.fontTable("sbix").isEmpty() &&
      font.fontTable("SVG ").isEmpty()) {
    return nullptr;
  }
  auto face = std::make_shared<PictureFace>();
  face->outlines = !font.fontTable("glyf").isEmpty() || !font.fontTable("CFF ").isEmpty() || !font.fontTable("CFF2").isEmpty();
  if (colr.size() < 14) {
    return face;
  }
  face->layered_glyphs = colr.mid(read_u32(colr, 4), static_cast<qsizetype>(read_u16(colr, 2)) * 6);
  face->layers = colr.mid(read_u32(colr, 8), static_cast<qsizetype>(read_u16(colr, 12)) * 4);
  if (read_u16(colr, 0) >= 1) {
    if (const auto list = static_cast<qsizetype>(read_u32(colr, 14)); list > 0) {
      const auto count = std::min<qsizetype>(read_u32(colr, list), std::max<qsizetype>(0, (colr.size() - list - 4) / 6));
      face->painted_glyphs.reserve(static_cast<std::size_t>(count));
      for (qsizetype index = 0; index < count; ++index) {
        face->painted_glyphs.push_back(static_cast<quint16>(read_u16(colr, list + 4 + index * 6)));
      }
    }
  }
  const auto cpal = font.fontTable("CPAL");
  const auto first_color = static_cast<qsizetype>(read_u32(cpal, 8)) + static_cast<qsizetype>(read_u16(cpal, 12)) * 4;
  for (qsizetype entry = 0; entry < static_cast<qsizetype>(read_u16(cpal, 2)); ++entry) {
    const auto at = first_color + entry * 4;
    if (at + 4 > cpal.size()) {
      break;
    }
    const auto part = [&cpal, at](int index) { return static_cast<int>(static_cast<uchar>(cpal[at + index])); };
    face->palette.push_back(qRgba(part(2), part(1), part(0), part(3)));
  }
  return face;
}

// Null for a face without pictures.
std::shared_ptr<const PictureFace> picture_face(const QRawFont& font, const QString& key) {
  static QHash<QString, std::shared_ptr<const PictureFace>> cache;
  static QMutex cache_mutex;
  if (key.isEmpty()) {
    return nullptr;
  }
  {
    QMutexLocker lock(&cache_mutex);
    if (const auto found = cache.constFind(key); found != cache.constEnd()) {
      return *found;
    }
  }
  auto face = read_picture_face(font);
  QMutexLocker lock(&cache_mutex);
  cache.insert(key, face);
  return face;
}

// `font` at `size` pixels. Made from the family: Qt's DirectWrite engine forgets that a face has colours
// when a raw font is only given another size.
QRawFont font_at_size(const QRawFont& font, int size) {
  QFont wanted(font.familyName());
  if (!font.styleName().isEmpty()) {
    wanted.setStyleName(font.styleName());
  }
  wanted.setStyle(font.style());
  wanted.setWeight(static_cast<QFont::Weight>(font.weight()));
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

struct PictureLayer {
  QPainterPath outline;  // for a size of one pixel
  QRgb color{0};
  bool text_color{false};
};

// One glyph's picture, as far as it is the same at every size.
struct PictureGlyph {
  bool picture{false};
  // Empty unless the engine draws these layers too: a face can have another version of its pictures, and
  // one text must not show both.
  std::vector<PictureLayer> layers;
  QRectF ink;  // for a size of one pixel
};

QRectF scaled(const QRectF& rect, double scale) {
  return rect.isNull() ? QRectF()
                       : QRectF(rect.left() * scale, rect.top() * scale, rect.width() * scale, rect.height() * scale);
}

std::vector<PictureLayer> read_layers(const PictureFace& face, const QRawFont& font, quint32 glyph) {
  constexpr qsizetype kGlyphRecord = 6;
  constexpr quint32 kTextColorEntry = 0xFFFF;
  qsizetype from = 0;
  qsizetype to = face.layered_glyphs.size() / kGlyphRecord;
  while (from < to) {
    const auto middle = from + (to - from) / 2;
    if (read_u16(face.layered_glyphs, middle * kGlyphRecord) < glyph) {
      from = middle + 1;
    } else {
      to = middle;
    }
  }
  const auto record = from * kGlyphRecord;
  if (record + kGlyphRecord > face.layered_glyphs.size() || read_u16(face.layered_glyphs, record) != glyph) {
    return {};
  }
  const auto units = font.unitsPerEm();
  if (!(units > 0.0)) {
    return {};
  }
  auto drawn = font;
  drawn.setPixelSize(units);
  std::vector<PictureLayer> layers;
  const auto first = static_cast<qsizetype>(read_u16(face.layered_glyphs, record + 2));
  const auto count = static_cast<qsizetype>(read_u16(face.layered_glyphs, record + 4));
  for (auto index = first; index < first + count && index * 4 + 4 <= face.layers.size(); ++index) {
    PictureLayer layer;
    layer.outline = QTransform::fromScale(1.0 / units, 1.0 / units).map(drawn.pathForGlyph(read_u16(face.layers, index * 4)));
    layer.outline.setFillRule(Qt::WindingFill);
    const auto entry = read_u16(face.layers, index * 4 + 2);
    layer.text_color = entry == kTextColorEntry;
    if (!layer.text_color && entry >= face.palette.size()) {
      return {};
    }
    layer.color = layer.text_color ? 0U : face.palette[entry];
    if (!layer.outline.isEmpty()) {
      layers.push_back(std::move(layer));
    }
  }
  return layers;
}

QRectF layers_ink(const std::vector<PictureLayer>& layers) {
  QRectF ink;
  for (const auto& layer : layers) {
    if (layer.text_color || qAlpha(layer.color) > 0) {
      ink = ink.isNull() ? layer.outline.boundingRect() : ink.united(layer.outline.boundingRect());
    }
  }
  return ink;
}

void fill_layers(QPainter& painter, const std::vector<PictureLayer>& layers, const QPointF& origin, double size,
                 const QColor& color) {
  const QTransform place(size, 0.0, 0.0, size, origin.x(), origin.y());
  for (const auto& layer : layers) {
    painter.fillPath(place.map(layer.outline), layer.text_color ? color : QColor::fromRgba(layer.color));
  }
}

Picture layers_image(const std::vector<PictureLayer>& layers, int size, const QColor& color) {
  const auto place = scaled(layers_ink(layers), size).toAlignedRect().adjusted(-1, -1, 1, 1);
  Picture picture{QImage(place.size(), QImage::Format_ARGB32_Premultiplied), -place.topLeft()};
  picture.image.fill(Qt::transparent);
  QPainter painter(&picture.image);
  painter.setRenderHint(QPainter::Antialiasing);
  fill_layers(painter, layers, QPointF(picture.origin), size, color);
  return picture;
}

Picture engine_image(const PictureFace& face, const QRawFont& font, quint32 glyph, int size, const QColor& color) {
  const auto sized = font_at_size(font, size);
  auto box = sized.boundingRect(glyph);
  if (face.outlines) {
    // Never of a face of bitmaps alone: Qt's FreeType engine draws none of its glyphs after that.
    box = box.united(sized.pathForGlyph(glyph).boundingRect());
  }
  if (box.isEmpty()) {
    return {};
  }
  // A picture may reach past the box its face gives.
  const int room = std::max(2, size / 8);
  const auto limit = QRect(-2 * size, -2 * size, 5 * size, 4 * size);
  const auto place = box.toAlignedRect().adjusted(-room, -room, room, room).intersected(limit);
  Picture picture{QImage(place.size(), QImage::Format_ARGB32_Premultiplied), -place.topLeft()};
  picture.image.fill(Qt::transparent);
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

// A PDF keeps an image's colours and its transparency apart, and a reader that scales the image mixes the
// black of its empty pixels into the rim. So each of those gets the colour of the nearest one with ink.
QImage with_colors_around(const QImage& picture) {
  constexpr int kShows = 16;  // what is fainter has lost its colour to the rounding
  constexpr int kFar = 1 << 20;
  auto image = picture.convertToFormat(QImage::Format_ARGB32);
  const int width = image.width();
  const int height = image.height();
  auto* pixels = reinterpret_cast<QRgb*>(image.bits());
  std::vector<int> away(static_cast<std::size_t>(width) * static_cast<std::size_t>(height));
  for (std::size_t at = 0; at < away.size(); ++at) {
    away[at] = qAlpha(pixels[at]) >= kShows ? 0 : kFar;
  }
  const auto take = [&](int x, int y, int dx, int dy, int step) {
    if (x + dx < 0 || x + dx >= width || y + dy < 0 || y + dy >= height) {
      return;
    }
    const auto row = static_cast<std::size_t>(width);
    const auto at = static_cast<std::size_t>(y) * row + static_cast<std::size_t>(x);
    const auto from = static_cast<std::size_t>(y + dy) * row + static_cast<std::size_t>(x + dx);
    if (away[from] + step < away[at]) {
      away[at] = away[from] + step;
      pixels[at] = (pixels[at] & 0xFF000000U) | (pixels[from] & 0x00FFFFFFU);
    }
  };
  for (int y = 0; y < height; ++y) {
    for (int x = 0; x < width; ++x) {
      take(x, y, -1, 0, 3);
      take(x, y, -1, -1, 4);
      take(x, y, 0, -1, 3);
      take(x, y, 1, -1, 4);
    }
    for (int x = width - 1; x >= 0; --x) {
      take(x, y, 1, 0, 3);
    }
  }
  for (int y = height - 1; y >= 0; --y) {
    for (int x = width - 1; x >= 0; --x) {
      take(x, y, 1, 0, 3);
      take(x, y, 1, 1, 4);
      take(x, y, 0, 1, 3);
      take(x, y, -1, 1, 4);
    }
    for (int x = 0; x < width; ++x) {
      take(x, y, -1, 0, 3);
    }
  }
  return image;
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
  // Apple's smiley has a speck of 40 in two corners of its bitmap.
  constexpr int kFaint = 48;
  const auto first = [](const auto& begin, const auto& end) {
    const auto at = std::find_if(begin, end, [](int alpha) { return alpha > kFaint; });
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

// Whether two drawings of one glyph show the same picture, apart from their edges and what one of them cuts.
bool same_picture(const Picture& one, const Picture& other) {
  constexpr int kSolid = 250;
  constexpr int kSameColor = 48;
  const auto shift = other.origin - one.origin;
  const auto shared = one.image.rect().intersected(other.image.rect().translated(-shift));
  int solid = 0;
  int different = 0;
  for (int y = shared.top(); y <= shared.bottom(); ++y) {
    const auto* line = reinterpret_cast<const QRgb*>(one.image.constScanLine(y));
    const auto* other_line = reinterpret_cast<const QRgb*>(other.image.constScanLine(y + shift.y()));
    for (int x = shared.left(); x <= shared.right(); ++x) {
      const auto here = line[x];
      const auto there = other_line[x + shift.x()];
      if (qAlpha(here) < kSolid || qAlpha(there) < kSolid) {
        continue;
      }
      ++solid;
      different += std::max({std::abs(qRed(here) - qRed(there)), std::abs(qGreen(here) - qGreen(there)),
                             std::abs(qBlue(here) - qBlue(there))}) > kSameColor
                       ? 1
                       : 0;
    }
  }
  return solid > 0 && different * 4 <= solid;
}

PictureGlyph read_picture_glyph(const PictureFace& face, const QRawFont& font, quint32 glyph) {
  constexpr int kComparingSize = 96;
  const QColor ink_color(Qt::black);  // color-literal-ok: only compared with itself
  PictureGlyph result;
  auto layers = read_layers(face, font, glyph);
  result.picture = !layers.empty() || (glyph <= 0xFFFFU && std::binary_search(face.painted_glyphs.begin(), face.painted_glyphs.end(),
                                                                            static_cast<quint16>(glyph)));
  if (!result.picture) {
    // A letter of its own outline is none; one without an outline that still has a box is a bitmap.
    result.picture = face.outlines ? font.pathForGlyph(glyph).isEmpty() && !font.boundingRect(glyph).isEmpty() : true;
  }
  if (!result.picture) {
    return result;
  }
  if (!layers.empty() && same_picture(engine_image(face, font, glyph, kComparingSize, ink_color),
                                      layers_image(layers, kComparingSize, ink_color))) {
    result.ink = layers_ink(layers);
    result.layers = std::move(layers);
    return result;
  }
  result.ink = scaled(picture_ink(engine_image(face, font, glyph, kMeasuringSize, ink_color)), 1.0 / kMeasuringSize);
  return result;
}

// Null for a glyph of a face without pictures.
std::shared_ptr<const PictureGlyph> picture_glyph(const QRawFont& font, quint32 glyph) {
  constexpr int kKeptGlyphs = 2000;
  static QCache<QString, std::shared_ptr<const PictureGlyph>> cache(kKeptGlyphs);
  static QMutex cache_mutex;
  const auto face_name = face_key(font);
  const auto face = picture_face(font, face_name);
  if (face == nullptr) {
    return nullptr;
  }
  const auto key = face_name + QLatin1Char('\n') + QString::number(glyph);
  {
    QMutexLocker lock(&cache_mutex);
    if (const auto* found = cache.object(key); found != nullptr) {
      return *found;
    }
  }
  const auto read = std::make_shared<const PictureGlyph>(read_picture_glyph(*face, font, glyph));
  QMutexLocker lock(&cache_mutex);
  cache.insert(key, new std::shared_ptr<const PictureGlyph>(read));
  return read;
}

// The picture as an image, `size` pixels large or as near to that as the engine goes. Kept, since a text is
// drawn again on every key.
struct SizedPicture {
  Picture picture;
  int size{0};
};

SizedPicture sized_picture(const PictureGlyph& picture, const QRawFont& font, quint32 glyph, int size, const QColor& color) {
  constexpr int kKeptKilobytes = 64 * 1024;
  static QCache<QString, SizedPicture> cache(kKeptKilobytes);
  static QMutex cache_mutex;
  const auto face_name = face_key(font);
  const auto key = face_name + QStringLiteral("\n%1 %2 %3").arg(glyph).arg(size).arg(color.rgba(), 0, 16);
  {
    QMutexLocker lock(&cache_mutex);
    if (const auto* found = cache.object(key); found != nullptr) {
      return *found;
    }
  }
  SizedPicture drawn;
  if (!picture.layers.empty()) {
    drawn = {layers_image(picture.layers, size, color), size};
  } else if (const auto face = picture_face(font, face_name); face != nullptr) {
    drawn = {engine_image(*face, font, glyph, size, color), size};
    if (size > kSafePictureSize && picture_ink(drawn.picture).isNull()) {
      drawn = {engine_image(*face, font, glyph, kSafePictureSize, color), kSafePictureSize};
    }
  }
  const auto kilobytes = std::max<qsizetype>(1, drawn.picture.image.sizeInBytes() / 1024);
  QMutexLocker lock(&cache_mutex);
  cache.insert(key, new SizedPicture(drawn), kilobytes);
  return drawn;
}

// font_draws_pictures of the face a text format names, which its letters need not come from.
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

// How many pixels a pixel of the painter's text becomes.
double painter_scale(const QPainter& painter) { return std::sqrt(std::abs(painter.combinedTransform().determinant())); }

#ifdef Q_OS_WIN
// DirectWrite draws no picture whose box covers more than some 280,000 pixels, the smiley from 501 px on,
// and says nothing. So the large ones are tried: a few rows from the middle of the picture show whether the
// rest is there.
bool engine_draws_as_large(const QPainter& painter, const QRawFont& font, quint32 glyph) {
  constexpr double kAlwaysDrawn = 200000.0;
  constexpr int kRows = 16;
  constexpr int kWidest = 16384;
  const auto given = painter.combinedTransform();
  const QTransform turned(given.m11(), given.m12(), given.m21(), given.m22(), 0.0, 0.0);
  const auto box = turned.mapRect(font.boundingRect(glyph));
  if (!(box.width() * box.height() > kAlwaysDrawn)) {
    return true;
  }
  constexpr int kKeptAnswers = 1000;
  static QCache<QString, bool> cache(kKeptAnswers);
  static QMutex cache_mutex;
  const auto key = face_key(font) + QStringLiteral("\n%1 %2 %3 %4 %5 %6")
                                        .arg(glyph)
                                        .arg(font.pixelSize())
                                        .arg(turned.m11(), 0, 'f', 3)
                                        .arg(turned.m12(), 0, 'f', 3)
                                        .arg(turned.m21(), 0, 'f', 3)
                                        .arg(turned.m22(), 0, 'f', 3);
  {
    QMutexLocker lock(&cache_mutex);
    if (const auto* found = cache.object(key); found != nullptr) {
      return *found;
    }
  }
  QImage rows(std::clamp(static_cast<int>(std::ceil(box.width())), 1, kWidest), kRows, QImage::Format_ARGB32_Premultiplied);
  rows.fill(Qt::transparent);
  {
    QGlyphRun run;
    run.setRawFont(font);
    run.setGlyphIndexes({glyph});
    run.setPositions({QPointF(0.0, 0.0)});
    QPainter trial(&rows);
    trial.setRenderHint(QPainter::TextAntialiasing);
    trial.setTransform(turned * QTransform::fromTranslate(-std::floor(box.left()), kRows / 2 - std::floor(box.center().y())));
    trial.drawGlyphRun(QPointF(0.0, 0.0), run);
  }
  bool drawn = false;
  for (int y = 0; y < rows.height() && !drawn; ++y) {
    const auto* line = reinterpret_cast<const QRgb*>(rows.constScanLine(y));
    drawn = std::any_of(line, line + rows.width(), [](QRgb pixel) { return qAlpha(pixel) > 0; });
  }
  QMutexLocker lock(&cache_mutex);
  cache.insert(key, new bool(drawn));
  return drawn;
}
#endif

}  // namespace

bool font_draws_pictures(const QRawFont& font) { return picture_face(font, face_key(font)) != nullptr; }

bool glyph_is_picture(const QRawFont& font, quint32 glyph) {
  const auto picture = picture_glyph(font, glyph);
  return picture != nullptr && picture->picture;
}

QRectF picture_glyph_ink(const QRawFont& font, quint32 glyph) {
  const auto picture = picture_glyph(font, glyph);
  return picture == nullptr ? QRectF() : scaled(picture->ink, font.pixelSize());
}

QRectF drawn_glyph_box(const QRawFont& font, quint32 glyph) {
  const auto box = font.boundingRect(glyph);
  const auto picture = picture_glyph(font, glyph);
  // Only layers say exactly where a picture ends.
  return picture == nullptr || picture->layers.empty() ? box : box.united(scaled(picture->ink, font.pixelSize()));
}

EnginePicture engine_picture(const QPainter& painter, const QRawFont& font, quint32 glyph) {
  const auto picture = picture_glyph(font, glyph);
  if (picture == nullptr || !picture->picture || picture->ink.isNull()) {
    return EnginePicture::Whole;
  }
#ifdef Q_OS_WIN
  if (!engine_draws_as_large(painter, font, glyph)) {
    return EnginePicture::Missing;
  }
#endif
#ifdef Q_OS_MACOS
  // CoreText's glyph runs leave out every picture that is turned, slanted or mirrored (QTextLine::draw
  // does not, and is not what draws text on macOS).
  if (const auto given = painter.combinedTransform();
      given.type() > QTransform::TxScale || given.m11() < 0.0 || given.m22() < 0.0) {
    return EnginePicture::Missing;
  }
#endif
  if (!picture->layers.empty()) {
    // DirectWrite keeps to the box of the plain outline, and the layers of some pictures are larger.
    const auto box = font.boundingRect(glyph);
    const auto ink = scaled(picture->ink, font.pixelSize());
    const auto lost = std::max({box.left() - ink.left(), box.top() - ink.top(), ink.right() - box.right(),
                                ink.bottom() - box.bottom()});
    if (lost * painter_scale(painter) > 0.5) {
      return EnginePicture::Cut;
    }
  }
  return EnginePicture::Whole;
}

bool painter_keeps_text(const QPainter& painter) {
  const auto* engine = painter.paintEngine();
  if (engine == nullptr) {
    return false;
  }
  switch (engine->type()) {
    case QPaintEngine::Pdf:
    case QPaintEngine::SVG:
    case QPaintEngine::Picture:
    case QPaintEngine::MacPrinter:
    case QPaintEngine::CoreGraphics:
      return true;
    default:
      return false;
  }
}

bool picture_needs_drawing(const QPainter& painter, const QRawFont& font, quint32 glyph) {
  if (painter_keeps_text(painter)) {
    const auto picture = picture_glyph(font, glyph);
    return picture != nullptr && picture->picture && !picture->ink.isNull();
  }
  // What only records the letters (Convert to Shape) gets them from the engine.
  const auto* engine = painter.paintEngine();
  return (engine == nullptr || engine->type() == QPaintEngine::Raster) &&
         engine_picture(painter, font, glyph) != EnginePicture::Whole;
}

void draw_picture_glyph(QPainter& painter, const QPointF& origin, const QRawFont& font, quint32 glyph,
                        const QColor& color) {
  const auto picture = picture_glyph(font, glyph);
  if (picture == nullptr || picture->ink.isNull()) {
    return;
  }
  const double seen = font.pixelSize() * painter_scale(painter);
  if (!std::isfinite(seen) || !(seen > 0.0)) {
    return;
  }
  const auto* engine = painter.paintEngine();
  const bool records = engine != nullptr && engine->type() == QPaintEngine::User;
  painter.save();
  if (!picture->layers.empty() && painter.opacity() >= 1.0 && !records) {
    painter.setRenderHint(QPainter::Antialiasing, painter.testRenderHint(QPainter::TextAntialiasing));
    fill_layers(painter, picture->layers, origin, font.pixelSize(), color);
  } else {
    // Twice as large as it is seen, so that it keeps its edges wherever between two pixels it stands.
    const int size = static_cast<int>(std::clamp(std::ceil(seen * 2.0), 1.0, static_cast<double>(kLargestPictureSize)));
    const auto drawn = sized_picture(*picture, font, glyph, size, color);
    if (!drawn.picture.image.isNull()) {
      const double scale = font.pixelSize() / drawn.size;
      painter.setRenderHint(QPainter::SmoothPixmapTransform);
      painter.drawImage(QRectF(origin - QPointF(drawn.picture.origin) * scale, QSizeF(drawn.picture.image.size()) * scale),
                        painter_keeps_text(painter) ? with_colors_around(drawn.picture.image) : drawn.picture.image);
    }
  }
  painter.restore();
}

double text_picture_advance_correction(const QTextCharFormat& format) {
  return format.property(kTextPictureAdvanceFormatProperty).toDouble();
}

double picture_glyph_advance(const QRawFont& font, quint32 glyph, double given) {
  if (font.pixelSize() <= kSafeAdvanceSize || !font_draws_pictures(font)) {
    return given;
  }
  const auto safe = font_at_size(font, kSafeAdvanceSize).advancesForGlyphIndexes({glyph}, QRawFont::UseDesignMetrics);
  const auto right = safe.isEmpty() ? given : safe.front().x() * font.pixelSize() / kSafeAdvanceSize;
  return std::abs(right - given) > 512.0 ? right : given;
}

void correct_picture_glyph_advances(QTextDocument& document) {
  struct Correction {
    int position{0};
    int length{0};
    double missing{0.0};
  };
  const auto lay_out = [](QTextLayout& layout) {
    QTextOption option;
    option.setWrapMode(QTextOption::NoWrap);
    option.setUseDesignMetrics(true);
    layout.setTextOption(option);
    layout.beginLayout();
    auto line = layout.createLine();
    if (line.isValid()) {
      line.setLineWidth(1.0e7);
    }
    layout.endLayout();
    return line;
  };
  const auto advance_of = [&lay_out](const QString& letters, const QFont& font) {
    QTextLayout layout(letters, font);
    const auto line = lay_out(layout);
    return line.isValid() ? line.cursorToX(static_cast<int>(letters.size())) - line.cursorToX(0) : 0.0;
  };
  std::vector<Correction> corrections;
  for (auto block = document.begin(); block.isValid(); block = block.next()) {
    for (auto it = block.begin(); !it.atEnd(); ++it) {
      const auto fragment = it.fragment();
      auto font = fragment.charFormat().font();
      if (font.pixelSize() <= kSafeAdvanceSize) {
        continue;
      }
      const auto text = fragment.text();
      // The pictures start after the letters, the keycaps (a digit and two signs) too.
      if (std::none_of(text.begin(), text.end(), [](QChar ch) { return ch.unicode() >= 0x2000; }) &&
          !font_family_draws_pictures(font)) {
        continue;
      }
      font.setLetterSpacing(QFont::AbsoluteSpacing, 0.0);
      QTextLayout whole(text, font);
      const auto line = lay_out(whole);
      const auto runs = line.isValid() ? line.glyphRuns() : QList<QGlyphRun>();
      if (std::none_of(runs.begin(), runs.end(), [](const QGlyphRun& run) { return font_draws_pictures(run.rawFont()); })) {
        continue;
      }
      auto safe_font = font;
      safe_font.setPixelSize(kSafeAdvanceSize);
      QHash<QString, double> known;
      QTextBoundaryFinder letters(QTextBoundaryFinder::Grapheme, text);
      for (qsizetype start = 0, end = letters.toNextBoundary(); end > start; start = end, end = letters.toNextBoundary()) {
        const auto letter = text.mid(start, end - start);
        auto missing = known.constFind(letter);
        if (missing == known.constEnd()) {
          const auto right = advance_of(letter, safe_font) * font.pixelSize() / kSafeAdvanceSize;
          missing = known.insert(letter, 1024.0 * std::round((right - advance_of(letter, font)) / 1024.0));
        }
        if (*missing != 0.0) {
          corrections.push_back({fragment.position() + static_cast<int>(start), static_cast<int>(end - start), *missing});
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
    format.setFontLetterSpacing(spacing + correction.missing);
    format.setProperty(kTextPictureAdvanceFormatProperty, correction.missing);
    cursor.setCharFormat(format);
  }
}

}  // namespace patchy::ui
