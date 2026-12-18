#include "ui/font_match_text_layer.hpp"

#include "core/font_match.hpp"
#include "core/layer_render_utils.hpp"
#include "psd/psd_text_runs.hpp"
#include "ui/text_font_service.hpp"

#include <QObject>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <initializer_list>

namespace patchy::ui {

QString font_match_face_style(const QString& family, const QString& style) {
  const auto is_regular = [](const QString& name) {
    const auto key = name.trimmed().toCaseFolded();
    return key.isEmpty() || key == QStringLiteral("regular") || key == QStringLiteral("normal");
  };
  if (is_regular(style)) {
    return {};
  }
  for (const auto& listed : available_text_family_styles(family)) {
    if (listed.compare(style.trimmed(), Qt::CaseInsensitive) == 0) {
      return listed;
    }
  }
  const auto flags = text_style_flags_for_name(style);
  const auto face = real_face_style_name(family, flags.bold, flags.italic);
  return is_regular(face) ? QString() : face;
}

double font_match_engine_tracking(double tracking) { return std::isfinite(tracking) ? tracking * 1000.0 : 0.0; }

bool font_match_family_available(const QString& family) {
  return !family.trimmed().isEmpty() && available_text_family_match(family).has_value();
}

QString font_match_missing_family_message(const QString& family) {
  return QObject::tr("No text layer was made: the font %1 is not available.").arg(family);
}

std::optional<FontMatchTextLine> draw_font_match_text_line(const QString& text, const FontMatchTextFace& face) {
  if (text.trimmed().isEmpty() || !font_match_family_available(face.family)) {
    return std::nullopt;
  }
  const int size = std::max(1, face.pixel_size);
  const auto flags = text_style_flags_for_style(face.family, face.style);
  // One style run over the line and one paragraph, through the serializers the PSD reader and
  // an editor commit share, so the Type tool edits the layer like any typed one.
  psd::PsdTextStyleRun run;
  run.start = 0;
  run.length = static_cast<int>(text.size());
  run.family = face.family.toStdString();
  run.size = size;
  run.color = RgbColor{static_cast<std::uint8_t>(face.color.red()), static_cast<std::uint8_t>(face.color.green()),
                       static_cast<std::uint8_t>(face.color.blue())};
  run.style = face.style.toStdString();
  run.bold = flags.bold;
  run.italic = flags.italic;
  run.tracking = font_match_engine_tracking(face.tracking);
  const std::array<psd::PsdTextStyleRun, 1> runs{run};
  psd::PsdTextParagraphRun paragraph;
  paragraph.start = 0;
  paragraph.length = static_cast<int>(text.size());
  const std::array<psd::PsdTextParagraphRun, 1> paragraphs{paragraph};

  FontMatchTextLine line;
  line.color = face.color;
  line.rich_text_runs = QString::fromStdString(psd::serialize_patchy_text_runs(runs));
  line.paragraph_runs = QString::fromStdString(psd::serialize_patchy_paragraph_runs(paragraphs));
  auto& settings = line.settings;
  settings.text = text;
  settings.family = face.family;
  settings.size = size;
  settings.bold = flags.bold;
  settings.italic = flags.italic;
  settings.anti_alias = face.anti_alias;
  settings.boxed = false;
  settings.html = document_html_from_text_runs(text, line.rich_text_runs, settings, face.color);

  auto rendered =
      render_text_pixels_with_local_rect(settings, face.color, 320, line.paragraph_runs, line.rich_text_runs);
  const auto ink = visible_alpha_local_bounds(rendered.pixels);
  if (rendered.pixels.empty() || !ink.has_value()) {
    return std::nullopt;
  }
  line.raster_offset = QPoint(static_cast<int>(std::floor(rendered.local_rect.left())),
                              static_cast<int>(std::floor(rendered.local_rect.top())));
  line.ink = *ink;
  line.metrics = rendered.metrics;
  line.pixels = std::move(rendered.pixels);
  return line;
}

QPoint font_match_text_origin(const FontMatchTextLine& line, QPoint ink_top_left) {
  return ink_top_left - line.raster_offset - QPoint(line.ink.x, line.ink.y);
}

QColor font_match_text_color(const QImage& selection) {
  const QImage pixels = selection.convertToFormat(QImage::Format_RGBA8888);
  const QColor fallback(Qt::black);  // color-literal-ok: text color of a document layer
  if (pixels.isNull()) {
    return fallback;
  }
  const auto ink = patchy::font_match_ink_from_rgba(pixels.constBits(), pixels.width(), pixels.height(),
                                                    static_cast<std::size_t>(pixels.bytesPerLine()));
  if (ink.width != pixels.width() || ink.height != pixels.height()) {
    return fallback;
  }
  // The pixels the comparison counts as full ink, then (thin or soft lettering) as ink at all.
  for (const float level : {0.9F, 0.5F}) {
    double red = 0.0;
    double green = 0.0;
    double blue = 0.0;
    std::int64_t count = 0;
    for (int y = 0; y < pixels.height(); ++y) {
      const auto* row = pixels.constScanLine(y);
      for (int x = 0; x < pixels.width(); ++x) {
        const auto* pixel = row + static_cast<std::ptrdiff_t>(x) * 4;
        if (ink.at(x, y) < level || pixel[3] < 128) {
          continue;
        }
        red += pixel[0];
        green += pixel[1];
        blue += pixel[2];
        ++count;
      }
    }
    if (count > 0) {
      const auto mean = [count](double sum) { return std::clamp(static_cast<int>(std::lround(sum / count)), 0, 255); };
      return QColor(mean(red), mean(green), mean(blue));  // color-literal-ok: text color of a document layer
    }
  }
  return fallback;
}

}  // namespace patchy::ui
