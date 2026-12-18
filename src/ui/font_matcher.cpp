#include "ui/font_matcher.hpp"

#include "ui/background_workers.hpp"
#include "ui/font_face_name_index.hpp"
#include "ui/text_font_service.hpp"

#include <QElapsedTimer>
#include <QFont>
#include <QFontDatabase>
#include <QGlyphRun>
#include <QPainter>
#include <QRawFont>
#include <QTextLayout>
#include <QTextOption>
#include <QThread>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <future>
#include <limits>
#include <mutex>
#include <utility>

namespace patchy::ui {

namespace {

// Each face draws the text at this pixel size; its ink is then resampled onto the comparison
// grid (at most FontMatchSettings::compare_height high), so it is always scaled down.
constexpr int kRenderPixelSize = 80;

}  // namespace

std::vector<FontMatchFace> font_match_faces() {
  ensure_headless_system_fonts_loaded();
  std::vector<FontMatchFace> faces;
  for (const auto& family : font_families_without_foundries(QFontDatabase::families())) {
    if (QFontDatabase::isPrivateFamily(family) ||
        patchy::font_match_family_draws_no_letters(family.toUtf8().toStdString())) {
      continue;  // the second: placeholder, barcode and symbol faces (docs/font-matching.md, "Fonts left out")
    }
    // Outline faces only: a bitmap font (Windows .fon) draws at its few fixed sizes.
    const auto styles = QFontDatabase::styles(family);
    if (styles.isEmpty()) {
      if (QFontDatabase::isScalable(family)) {
        faces.push_back({family, QString()});
      }
      continue;
    }
    for (const auto& style : styles) {
      if (QFontDatabase::isScalable(family, style)) {
        faces.push_back({family, style});
      }
    }
  }
  return faces;
}

const std::vector<double>& font_match_tracking_values() {
  // Tight, none, and three widths of the letter spacing headings and logos use.
  static const std::vector<double> values{0.0, -0.03, 0.05, 0.12, 0.25};
  return values;
}

std::optional<std::vector<patchy::FontMatchInk>> render_font_match_texts(const FontMatchFace& face,
                                                                        const QString& text, int pixel_size,
                                                                        const std::vector<double>& trackings) {
  QFont font = QFontDatabase::font(face.family, face.style, 12);
  font.setPixelSize(std::max(1, pixel_size));
  font.setStyleStrategy(static_cast<QFont::StyleStrategy>(QFont::NoFontMerging | QFont::PreferAntialias));
  font.setHintingPreference(QFont::PreferNoHinting);
  font.setKerning(true);
  // Only a face that draws every typed character itself takes part (no fallback font).
  const QRawFont raw = QRawFont::fromFont(font);
  if (!raw.isValid()) {
    return std::nullopt;
  }
  for (const auto code : text.toUcs4()) {
    if (!QChar::isSpace(code) && !raw.supportsCharacter(code)) {
      return std::nullopt;
    }
  }
  // Shaped once; each letter spacing moves the glyphs, the way QFont's absolute letter
  // spacing adds the same amount after every glyph.
  QTextLayout layout(text, font);
  QTextOption option;
  option.setWrapMode(QTextOption::NoWrap);
  layout.setTextOption(option);
  layout.beginLayout();
  QTextLine line = layout.createLine();
  if (!line.isValid()) {
    layout.endLayout();
    return std::nullopt;
  }
  line.setLineWidth(1.0e6);
  layout.endLayout();
  const auto runs = layout.glyphRuns();
  qsizetype glyphs = 0;
  for (const auto& run : runs) {
    glyphs += run.glyphIndexes().size();
  }
  const double natural = std::max(1.0, line.naturalTextWidth());
  const double pad = pixel_size;
  std::vector<patchy::FontMatchInk> inks;
  inks.reserve(trackings.size());
  for (const double tracking : trackings) {
    const double step = tracking * pixel_size;
    const double spread = step * static_cast<double>(std::max<qsizetype>(0, glyphs - 1));
    const int width = static_cast<int>(std::ceil(natural + std::abs(spread) + 2.0 * pad));
    const int height = static_cast<int>(std::ceil(line.height() + 2.0 * pad));
    if (width <= 0 || height <= 0 || width > 32768) {
      return std::nullopt;
    }
    QImage image(width, height, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    {
      QPainter painter(&image);
      painter.setRenderHint(QPainter::TextAntialiasing, true);
      painter.setPen(Qt::black);  // color-literal-ok: ink for the match, read back as alpha, never shown
      const QPointF origin(pad + std::max(0.0, -spread), pad);
      qsizetype index = 0;
      for (auto run : runs) {
        auto positions = run.positions();
        for (auto& position : positions) {
          position.rx() += step * static_cast<double>(index++);
        }
        run.setPositions(positions);
        painter.drawGlyphRun(origin, run);
      }
    }
    patchy::FontMatchInk ink;
    ink.width = width;
    ink.height = height;
    ink.values.resize(static_cast<std::size_t>(width) * height);
    for (int y = 0; y < height; ++y) {
      const auto* row = reinterpret_cast<const QRgb*>(image.constScanLine(y));
      for (int x = 0; x < width; ++x) {
        ink.values[static_cast<std::size_t>(y) * width + x] = static_cast<float>(qAlpha(row[x]) / 255.0);
      }
    }
    inks.push_back(std::move(ink));
  }
  return inks;
}

std::optional<patchy::FontMatchInk> render_font_match_text(const FontMatchFace& face, const QString& text,
                                                           int pixel_size, double tracking) {
  auto inks = render_font_match_texts(face, text, pixel_size, {tracking});
  if (!inks.has_value() || inks->empty()) {
    return std::nullopt;
  }
  return std::move(inks->front());
}

QString font_match_row_text(const QString& text, const std::function<bool(const QString&)>& fits) {
  if (!fits || fits(text)) {
    return text;
  }
  const auto words = text.split(QLatin1Char(' '), Qt::SkipEmptyParts);
  const auto start = [&words](qsizetype count) { return words.mid(0, count).join(QLatin1Char(' ')); };
  // More words never fit better, so the longest start that fits is found by halving.
  qsizetype best = 1;
  qsizetype low = 2;
  qsizetype high = words.size() - 1;
  while (low <= high) {
    const qsizetype middle = low + (high - low) / 2;
    if (fits(start(middle))) {
      best = middle;
      low = middle + 1;
    } else {
      high = middle - 1;
    }
  }
  return words.size() <= 1 ? text : start(best);
}

std::optional<patchy::FontMatchTarget> prepare_font_match_target(const FontMatchRequest& request, QString& error) {
  const QImage pixels = request.selection.convertToFormat(QImage::Format_RGBA8888);
  if (pixels.isNull()) {
    error = QObject::tr("There is nothing in the selection to compare.");
    return std::nullopt;
  }
  const auto ink = patchy::font_match_ink_from_rgba(pixels.constBits(), pixels.width(), pixels.height(),
                                                    static_cast<std::size_t>(pixels.bytesPerLine()));
  auto target = patchy::font_match_prepare_target(ink, request.settings);
  if (!target.has_value()) {
    error = QObject::tr("The selection holds no text to compare: select one line of text.");
  }
  return target;
}

FontMatchOutcome run_font_match(const FontMatchRequest& request, const std::atomic<bool>& cancel,
                                const std::function<void(int, int)>& progress, const std::function<void()>& pump) {
  FontMatchOutcome outcome;
  const QString text = request.text.simplified();
  if (text.isEmpty()) {
    outcome.error = QObject::tr("Type the text the selection shows.");
    return outcome;
  }
  const auto target = prepare_font_match_target(request, outcome.error);
  if (!target.has_value()) {
    return outcome;
  }

  struct FaceResult {
    bool drawn = false;
    double cost = std::numeric_limits<double>::infinity();
    double pixel_size = 0.0;
    double tracking = 0.0;
  };
  // One face's drawings at every letter spacing, waiting for a scoring worker.
  struct Drawn {
    int index = 0;
    std::vector<std::pair<double, patchy::FontMatchInk>> inks;
  };
  const auto total = static_cast<int>(request.faces.size());
  std::vector<FaceResult> results(request.faces.size());
  std::mutex queue_mutex;
  std::condition_variable queue_changed;
  std::deque<Drawn> queue;
  bool drawing_done = false;
  std::atomic<int> done{0};

  const auto score_face = [&](Drawn& drawn) {
    auto& result = results[static_cast<std::size_t>(drawn.index)];
    for (const auto& [tracking, ink] : drawn.inks) {
      const auto score = patchy::font_match_score(*target, ink, request.settings);
      if (score.has_value() && score->cost < result.cost) {
        result.cost = score->cost;
        result.tracking = tracking;
        result.pixel_size =
            kRenderPixelSize * static_cast<double>(target->box.height()) / static_cast<double>(score->box.height());
      }
    }
    const int finished = done.fetch_add(1) + 1;
    if (progress) {
      progress(finished, total);
    }
  };
  // Scoring (core/font_match, no Qt) runs on workers while this thread draws.
  const auto score_work = [&] {
    for (;;) {
      Drawn drawn;
      {
        std::unique_lock<std::mutex> lock(queue_mutex);
        queue_changed.wait(lock, [&] { return !queue.empty() || drawing_done; });
        if (queue.empty()) {
          return;
        }
        drawn = std::move(queue.front());
        queue.pop_front();
      }
      queue_changed.notify_all();
      if (!cancel.load(std::memory_order_relaxed)) {
        score_face(drawn);
      }
    }
  };
  std::vector<std::future<void>> workers;
  if constexpr (!kBackgroundWorkRunsInline) {
    const int count = std::clamp(QThread::idealThreadCount() - 1, 1, 16);
    for (int i = 0; i < count; ++i) {
      workers.push_back(launch_async(score_work));
    }
  } else {
    (void)score_work;  // single-threaded web build: score_face runs right after each drawing
  }
  // Drawing stays on this thread (the GUI thread): Qt's font engines on worker threads that
  // live on (std::async's pool on Windows) gave one run's faces the glyphs of other faces in
  // the next run. `pump` lets the caller turn its event loop between faces.
  QElapsedTimer since_pump;
  since_pump.start();
  constexpr std::size_t kMaxWaiting = 64;
  for (int index = 0; index < total && !cancel.load(); ++index) {
    Drawn drawn;
    drawn.index = index;
    const auto& trackings = font_match_tracking_values();
    if (auto rendered = render_font_match_texts(request.faces[static_cast<std::size_t>(index)], text,
                                                kRenderPixelSize, trackings);
        rendered.has_value()) {
      for (std::size_t i = 0; i < rendered->size(); ++i) {
        drawn.inks.emplace_back(trackings[i], std::move((*rendered)[i]));
      }
    }
    if (drawn.inks.empty()) {
      const int finished = done.fetch_add(1) + 1;
      if (progress) {
        progress(finished, total);
      }
      continue;
    }
    results[static_cast<std::size_t>(index)].drawn = true;
    if constexpr (kBackgroundWorkRunsInline) {
      score_face(drawn);
    } else {
      std::unique_lock<std::mutex> lock(queue_mutex);
      // Bounded: drawings wait in memory only until a worker is free.
      while (queue.size() >= kMaxWaiting) {
        queue_changed.wait_for(lock, std::chrono::milliseconds(15));
        if (pump) {
          lock.unlock();
          pump();
          lock.lock();
        }
      }
      queue.push_back(std::move(drawn));
      lock.unlock();
      queue_changed.notify_all();
    }
    if (pump && since_pump.elapsed() >= 15) {
      pump();
      since_pump.restart();
    }
  }
  {
    const std::lock_guard<std::mutex> lock(queue_mutex);
    drawing_done = true;
  }
  queue_changed.notify_all();
  for (auto& worker : workers) {
    while (worker.wait_for(std::chrono::milliseconds(15)) != std::future_status::ready) {
      if (pump) {
        pump();
      }
    }
    worker.get();
  }
  if (cancel.load()) {
    outcome.cancelled = true;
    return outcome;
  }

  std::vector<int> order;
  for (int i = 0; i < total; ++i) {
    const auto& result = results[static_cast<std::size_t>(i)];
    if (!result.drawn) {
      ++outcome.faces_skipped;
      continue;
    }
    ++outcome.faces_tried;
    if (std::isfinite(result.cost)) {
      order.push_back(i);
    }
  }
  // Best first; ties keep the database order, so a run gives the same list every time.
  std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
    return results[static_cast<std::size_t>(a)].cost < results[static_cast<std::size_t>(b)].cost;
  });
  // A face whose drawing is the same as the one ranked just above it (the same glyphs under
  // another family name: "Cambria Math", the "UI" twin of a family) is listed once, under the
  // name that comes first in the database.
  const auto keep = static_cast<std::size_t>(std::max(1, request.max_results));
  const FaceResult* previous = nullptr;
  for (const int index : order) {
    if (outcome.candidates.size() >= keep) {
      break;
    }
    const auto& face = request.faces[static_cast<std::size_t>(index)];
    const auto& result = results[static_cast<std::size_t>(index)];
    if (previous != nullptr && previous->cost == result.cost && previous->pixel_size == result.pixel_size &&
        previous->tracking == result.tracking) {
      continue;
    }
    previous = &result;
    outcome.candidates.push_back({face.family, face.style, result.cost, result.pixel_size, result.tracking, -1});
  }
  return outcome;
}

}  // namespace patchy::ui
