#include "ui/layer_menu_icons.hpp"

#include "ui/action_icons.hpp"
#include "ui/theme_palette.hpp"

#include <QLinearGradient>
#include <QPaintEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QRectF>
#include <QString>

#include <algorithm>
#include <cmath>
#include <utility>

namespace patchy::ui {

namespace {

// Every glyph here is authored on a 16 x 16 area, the size a menu draws it at, with fills on
// whole units and 1-unit outlines centered on half units so they land on whole pixels at 100%.
constexpr qreal kGlyphSize = 16.0;

[[nodiscard]] QColor faded(QColor color, qreal alpha) {
  color.setAlphaF(static_cast<float>(alpha * color.alphaF()));
  return color;
}

[[nodiscard]] QPainterPath rounded(const QRectF& rect, qreal radius) {
  QPainterPath path;
  path.addRoundedRect(rect, radius, radius);
  return path;
}

[[nodiscard]] QPen outline_pen(const QColor& ink, qreal width = 1.0) {
  return QPen(ink, width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
}

// The chip the effect marks are drawn on: the stand-in for a layer's content.
constexpr QRectF kChip(2.5, 2.5, 11.0, 11.0);
constexpr qreal kChipRadius = 2.0;

void stroke_chip(QPainter& painter, const QColor& ink) {
  painter.setPen(outline_pen(ink));
  painter.setBrush(Qt::NoBrush);
  painter.drawRoundedRect(kChip, kChipRadius, kChipRadius);
}

// Diagonal hatching across `area`: the stand-in for a pattern.
void draw_hatch(QPainter& painter, const QPainterPath& area, const QColor& ink, qreal step) {
  painter.save();
  painter.setClipPath(area, Qt::IntersectClip);
  painter.setPen(QPen(ink, 1.2, Qt::SolidLine, Qt::FlatCap));
  const auto bounds = area.boundingRect();
  const auto reach = bounds.width() + bounds.height();
  for (qreal offset = step / 2.0; offset < reach; offset += step) {
    painter.drawLine(QPointF(bounds.left() + offset, bounds.top() - 1.0),
                     QPointF(bounds.left() + offset - bounds.height() - 2.0, bounds.bottom() + 1.0));
  }
  painter.restore();
}

void paint_drop_shadow(QPainter& painter, const QColor& ink) {
  // The chip with its shadow thrown down and to the right.
  painter.setPen(Qt::NoPen);
  painter.setBrush(faded(ink, 0.4));
  painter.drawRoundedRect(QRectF(5.0, 5.0, 10.0, 10.0), kChipRadius, kChipRadius);
  painter.setBrush(ink);
  painter.drawRoundedRect(QRectF(1.0, 1.0, 10.0, 10.0), kChipRadius, kChipRadius);
}

void paint_inner_shadow(QPainter& painter, const QColor& ink) {
  // An outlined chip with a shaded band inside its top and left edges.
  const auto inside = rounded(QRectF(3.0, 3.0, 10.0, 10.0), 1.5);
  QPainterPath lit;
  lit.addRect(QRectF(7.0, 7.0, 7.0, 7.0));
  painter.setPen(Qt::NoPen);
  painter.setBrush(faded(ink, 0.5));
  painter.drawPath(inside.subtracted(lit));
  stroke_chip(painter, ink);
}

void paint_outer_glow(QPainter& painter, const QColor& ink) {
  // A small chip with two rings of light around it.
  const auto glow = theme().icon_accent;
  painter.setPen(Qt::NoPen);
  painter.setBrush(faded(glow, 0.28));
  painter.drawRoundedRect(QRectF(0.5, 0.5, 15.0, 15.0), 5.0, 5.0);
  painter.setBrush(faded(glow, 0.6));
  painter.drawRoundedRect(QRectF(2.5, 2.5, 11.0, 11.0), 3.5, 3.5);
  painter.setBrush(ink);
  painter.drawRoundedRect(QRectF(5.0, 5.0, 6.0, 6.0), 1.5, 1.5);
}

void paint_inner_glow(QPainter& painter, const QColor& ink) {
  // An outlined chip with light coming in from its edge and fading toward the middle.
  const auto glow = theme().icon_accent;
  const auto outer = rounded(QRectF(3.0, 3.0, 10.0, 10.0), 1.5);
  const auto middle = rounded(QRectF(5.0, 5.0, 6.0, 6.0), 1.0);
  const auto center = rounded(QRectF(7.0, 7.0, 2.0, 2.0), 0.5);
  painter.setPen(Qt::NoPen);
  painter.setBrush(faded(glow, 0.75));
  painter.drawPath(outer.subtracted(middle));
  painter.setBrush(faded(glow, 0.32));
  painter.drawPath(middle.subtracted(center));
  stroke_chip(painter, ink);
}

void paint_bevel_emboss(QPainter& painter, const QColor& ink) {
  // A raised block seen from above: a flat top, four sloped sides, the lower and right
  // sides in shade.
  const QRectF outer(2.5, 2.5, 11.0, 11.0);
  const QRectF top(5.5, 5.5, 5.0, 5.0);
  QPainterPath shade;
  shade.moveTo(outer.bottomLeft());
  shade.lineTo(top.bottomLeft());
  shade.lineTo(top.bottomRight());
  shade.lineTo(top.topRight());
  shade.lineTo(outer.topRight());
  shade.lineTo(outer.bottomRight());
  shade.closeSubpath();
  painter.setPen(Qt::NoPen);
  painter.setBrush(faded(ink, 0.45));
  painter.drawPath(shade);
  painter.setPen(QPen(ink, 1.0, Qt::SolidLine, Qt::SquareCap, Qt::MiterJoin));
  painter.setBrush(Qt::NoBrush);
  painter.drawRect(outer);
  painter.drawRect(top);
  painter.drawLine(outer.topLeft(), top.topLeft());
  painter.drawLine(outer.topRight(), top.topRight());
  painter.drawLine(outer.bottomLeft(), top.bottomLeft());
  painter.drawLine(outer.bottomRight(), top.bottomRight());
}

void paint_satin(QPainter& painter, const QColor& ink) {
  // An outlined chip with two folds of sheen sweeping across it.
  painter.save();
  painter.setClipPath(rounded(QRectF(3.0, 3.0, 10.0, 10.0), 1.5), Qt::IntersectClip);
  painter.setBrush(Qt::NoBrush);
  painter.setPen(QPen(faded(ink, 0.6), 1.8, Qt::SolidLine, Qt::FlatCap));
  for (const qreal lift : {0.0, 4.5}) {
    QPainterPath fold(QPointF(2.0, 12.5 - lift));
    fold.cubicTo(QPointF(6.5, 12.5 - lift), QPointF(8.0, 6.0 - lift), QPointF(14.0, 7.5 - lift));
    painter.drawPath(fold);
  }
  painter.restore();
  stroke_chip(painter, ink);
}

void paint_color_overlay(QPainter& painter, const QColor& ink) {
  // The chip covered with one color.
  painter.setPen(outline_pen(ink));
  painter.setBrush(theme().icon_accent);
  painter.drawRoundedRect(kChip, kChipRadius, kChipRadius);
}

void paint_gradient_overlay(QPainter& painter, const QColor& ink) {
  // The chip covered with a ramp from full ink to none.
  QLinearGradient ramp(QPointF(kChip.left(), 0.0), QPointF(kChip.right(), 0.0));
  ramp.setColorAt(0.0, ink);
  ramp.setColorAt(1.0, faded(ink, 0.0));
  painter.setPen(outline_pen(ink));
  painter.setBrush(ramp);
  painter.drawRoundedRect(kChip, kChipRadius, kChipRadius);
}

void paint_pattern_overlay(QPainter& painter, const QColor& ink) {
  // The chip covered with a hatch.
  draw_hatch(painter, rounded(QRectF(3.0, 3.0, 10.0, 10.0), 1.5), faded(ink, 0.75), 3.0);
  stroke_chip(painter, ink);
}

void paint_stroke(QPainter& painter, const QColor& ink) {
  // A pale chip with a heavy line drawn around its edge.
  painter.setPen(Qt::NoPen);
  painter.setBrush(faded(ink, 0.4));
  painter.drawRoundedRect(QRectF(5.0, 5.0, 6.0, 6.0), 1.0, 1.0);
  painter.setPen(QPen(theme().icon_accent, 2.0, Qt::SolidLine, Qt::SquareCap, Qt::RoundJoin));
  painter.setBrush(Qt::NoBrush);
  painter.drawRoundedRect(QRectF(2.0, 2.0, 12.0, 12.0), 2.5, 2.5);
}

// The tile of a fill layer: the whole icon, as a fill layer covers the whole canvas.
constexpr QRectF kFillTile(0.5, 0.5, 15.0, 15.0);
constexpr qreal kFillTileRadius = 2.0;

void frame_fill_tile(QPainter& painter) {
  painter.setPen(outline_pen(theme().layer_thumbnail_border));
  painter.setBrush(Qt::NoBrush);
  painter.drawRoundedRect(kFillTile, kFillTileRadius, kFillTileRadius);
}

}  // namespace

QIcon fill_layer_menu_icon(FillLayerMenuIcon kind) {
  switch (kind) {
    case FillLayerMenuIcon::SolidColor:
      return themed_glyph_icon(QStringLiteral("fill-layer-solid-color"), kGlyphSize, &ThemePalette::icon_ink,
                               [](QPainter& painter, const QColor&) {
                                 painter.setPen(Qt::NoPen);
                                 painter.setBrush(theme().icon_accent);
                                 painter.drawRoundedRect(kFillTile, kFillTileRadius, kFillTileRadius);
                                 frame_fill_tile(painter);
                               });
    case FillLayerMenuIcon::Gradient:
      return themed_glyph_icon(QStringLiteral("fill-layer-gradient"), kGlyphSize, &ThemePalette::icon_ink,
                               [](QPainter& painter, const QColor& ink) {
                                 QLinearGradient ramp(kFillTile.topLeft(), kFillTile.bottomRight());
                                 ramp.setColorAt(0.0, ink);
                                 ramp.setColorAt(1.0, theme().icon_surface);
                                 painter.setPen(Qt::NoPen);
                                 painter.setBrush(ramp);
                                 painter.drawRoundedRect(kFillTile, kFillTileRadius, kFillTileRadius);
                                 frame_fill_tile(painter);
                               });
    case FillLayerMenuIcon::Pattern:
      break;
  }
  return themed_glyph_icon(QStringLiteral("fill-layer-pattern"), kGlyphSize, &ThemePalette::icon_ink,
                           [](QPainter& painter, const QColor& ink) {
                             const auto tile = rounded(kFillTile, kFillTileRadius);
                             painter.fillPath(tile, theme().icon_surface);
                             draw_hatch(painter, tile, ink, 4.0);
                             frame_fill_tile(painter);
                           });
}

QIcon layer_style_effect_menu_icon(LayerStyleEffect effect) {
  const auto icon = [](const char* name, void (*glyph)(QPainter&, const QColor&)) {
    return themed_glyph_icon(QString::fromLatin1(name), kGlyphSize, &ThemePalette::icon_ink, glyph);
  };
  switch (effect) {
    case LayerStyleEffect::BevelEmboss:
      return icon("layer-style-bevel-emboss", paint_bevel_emboss);
    case LayerStyleEffect::Stroke:
      return icon("layer-style-stroke", paint_stroke);
    case LayerStyleEffect::InnerShadow:
      return icon("layer-style-inner-shadow", paint_inner_shadow);
    case LayerStyleEffect::InnerGlow:
      return icon("layer-style-inner-glow", paint_inner_glow);
    case LayerStyleEffect::Satin:
      return icon("layer-style-satin", paint_satin);
    case LayerStyleEffect::ColorOverlay:
      return icon("layer-style-color-overlay", paint_color_overlay);
    case LayerStyleEffect::GradientOverlay:
      return icon("layer-style-gradient-overlay", paint_gradient_overlay);
    case LayerStyleEffect::PatternOverlay:
      return icon("layer-style-pattern-overlay", paint_pattern_overlay);
    case LayerStyleEffect::OuterGlow:
      return icon("layer-style-outer-glow", paint_outer_glow);
    case LayerStyleEffect::DropShadow:
      break;
  }
  return icon("layer-style-drop-shadow", paint_drop_shadow);
}

namespace {

// WCAG relative luminance and contrast ratio, for IconMark's plate decision.
[[nodiscard]] double relative_luminance(const QColor& color) {
  const auto channel = [](double value) {
    return value <= 0.03928 ? value / 12.92 : std::pow((value + 0.055) / 1.055, 2.4);
  };
  return 0.2126 * channel(color.redF()) + 0.7152 * channel(color.greenF()) + 0.0722 * channel(color.blueF());
}

[[nodiscard]] double contrast(const QColor& a, const QColor& b) {
  const auto la = relative_luminance(a);
  const auto lb = relative_luminance(b);
  return (std::max(la, lb) + 0.05) / (std::min(la, lb) + 0.05);
}

}  // namespace

IconMark::IconMark(QIcon icon, QSize icon_size, int padding, QWidget* parent)
    : QWidget(parent), icon_(std::move(icon)), icon_size_(icon_size) {
  setFixedSize(icon_size + QSize(2 * std::max(0, padding), 2 * std::max(0, padding)));
  setAttribute(Qt::WA_TransparentForMouseEvents);
  setFocusPolicy(Qt::NoFocus);
}

void IconMark::set_surface_roles(QColor ThemePalette::* surface, QColor ThemePalette::* plate) {
  if (surface_role_ == surface && plate_role_ == plate) {
    return;
  }
  surface_role_ = surface;
  plate_role_ = plate;
  update();
}

bool IconMark::plate_shown() const {
  if (surface_role_ == nullptr || plate_role_ == nullptr) {
    return false;
  }
  // The marks are drawn in the icon ink with parts in the icon accent: the ink has to read as
  // a drawing on the surface, the accent at least as a shape.
  constexpr double kMinimumInkContrast = 3.0;
  constexpr double kMinimumAccentContrast = 1.5;
  const auto& surface = theme().*surface_role_;
  return contrast(theme().icon_ink, surface) < kMinimumInkContrast ||
         contrast(theme().icon_accent, surface) < kMinimumAccentContrast;
}

void IconMark::paintEvent(QPaintEvent* event) {
  Q_UNUSED(event);
  QPainter painter(this);
  if (plate_shown()) {
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(theme().*plate_role_);
    painter.drawRoundedRect(QRectF(rect()), 3.0, 3.0);
  }
  QRect target(QPoint(0, 0), icon_size_);
  target.moveCenter(rect().center());
  icon_.paint(&painter, target, Qt::AlignCenter, isEnabled() ? QIcon::Normal : QIcon::Disabled);
}

QIcon layer_style_presets_menu_icon() {
  return themed_glyph_icon(QStringLiteral("layer-style-presets"), kGlyphSize, &ThemePalette::icon_ink,
                           [](QPainter& painter, const QColor& ink) {
                             // Four saved styles in a tray: two filled, two outlined.
                             painter.setPen(Qt::NoPen);
                             painter.setBrush(ink);
                             painter.drawRoundedRect(QRectF(1.0, 1.0, 6.0, 6.0), 1.5, 1.5);
                             painter.setBrush(theme().icon_accent);
                             painter.drawRoundedRect(QRectF(9.0, 9.0, 6.0, 6.0), 1.5, 1.5);
                             painter.setPen(outline_pen(ink));
                             painter.setBrush(Qt::NoBrush);
                             painter.drawRoundedRect(QRectF(9.5, 1.5, 5.0, 5.0), 1.2, 1.2);
                             painter.drawRoundedRect(QRectF(1.5, 9.5, 5.0, 5.0), 1.2, 1.2);
                           });
}

}  // namespace patchy::ui
