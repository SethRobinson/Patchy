#include "ui/open_font_index.hpp"

#include "formats/zstd/zstd.h"
#include "ui/background_workers.hpp"
#include "ui/open_font_catalog.hpp"
#include "ui/user_fonts.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSet>
#include <QStandardPaths>
#include <QThread>

#include <algorithm>
#include <chrono>
#include <future>
#include <iterator>
#include <set>
#include <utility>

namespace patchy::ui {

namespace {

constexpr auto kIndexFileName = "patchy-font-index-1.bin";
constexpr auto kLicensesFileName = "patchy-font-index-1-licenses.txt";

QUrl release_url(const char* name) {
  return QUrl(QStringLiteral("https://github.com/SethRobinson/Patchy/releases/download/font-index-1/") +
              QLatin1String(name));
}

std::vector<DownloadableModelFile>& testing_files() {
  static std::vector<DownloadableModelFile> files;
  return files;
}

QString text_of(std::string_view name) {
  return QString::fromUtf8(name.data(), static_cast<qsizetype>(name.size()));
}

// One style whichever way its name is written ("Semi Bold", "SemiBold").
QString face_key(const QString& family, const QString& style) {
  auto plain = style.toCaseFolded().remove(QLatin1Char(' '));
  if (plain.isEmpty() || plain == QLatin1String("normal") || plain == QLatin1String("roman")) {
    plain = QStringLiteral("regular");
  }
  return family.toCaseFolded() + QLatin1Char('\n') + plain;
}

// The text as the index can draw it: its straight quotes stand in for the curly ones.
std::string index_text(const QString& text) {
  auto plain = text.simplified();
  for (const auto& [curly, straight] : {std::pair{u'\u2018', u'\''}, std::pair{u'\u2019', u'\''},
                                        std::pair{u'\u201c', u'"'}, std::pair{u'\u201d', u'"'}}) {
    plain.replace(QChar(curly), QChar(straight));
  }
  return plain.toUtf8().toStdString();
}

// One candidate while the blocks are scored, with the place it has in the index for a stable order.
struct Scored {
  FontMatchCandidate candidate;
  std::size_t order = 0;
  std::size_t family_order = 0;  // the place of the family's first style
};

}  // namespace

const std::vector<DownloadableModelFile>& open_font_index_files() {
  if (!testing_files().empty()) {
    return testing_files();
  }
  static const std::vector<DownloadableModelFile> files{
      {QLatin1String(kIndexFileName), release_url(kIndexFileName), 38068175,
       QByteArrayLiteral("d2cf5dfcaa84a283c1e116f4bbf66997097552197b03f38aaba37e0d1c494b37")},
      {QLatin1String(kLicensesFileName), release_url(kLicensesFileName), 222324,
       QByteArrayLiteral("2c78f5514be3247fc6e2e6bbbce135fc7ed6a90db61a21fd1ab2216b40971a7b")},
  };
  return files;
}

qint64 open_font_index_bytes() {
  qint64 total = 0;
  for (const auto& file : open_font_index_files()) {
    total += file.size;
  }
  return total;
}

QString open_font_index_folder() {
#ifdef Q_OS_WASM
  return {};
#else
  if (const auto override_dir = qEnvironmentVariable("PATCHY_FONT_INDEX_DIR"); !override_dir.isEmpty()) {
    return QDir::cleanPath(override_dir);
  }
  const auto base = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
  return base.isEmpty() ? QString() : base + QStringLiteral("/font-index");
#endif
}

bool open_font_index_present() {
  const auto folder = open_font_index_folder();
  const auto& files = open_font_index_files();
  return !folder.isEmpty() && std::all_of(files.begin(), files.end(), [&folder](const DownloadableModelFile& file) {
    return QFileInfo(QDir(folder).filePath(file.name)).size() == file.size;
  });
}

QUrl open_font_index_license_url() {
  const auto& licenses = open_font_index_files().back();
  const auto saved = QDir(open_font_index_folder()).filePath(licenses.name);
  return QFileInfo(saved).isFile() ? QUrl::fromLocalFile(saved) : licenses.url;
}

bool delete_open_font_index(QString* error) {
  const auto folder = open_font_index_folder();
  QStringList failed;
  for (const auto& file : open_font_index_files()) {
    const auto path = QDir(folder).filePath(file.name);
    if (!folder.isEmpty() && QFileInfo(path).isFile() && !QFile::remove(path)) {
      failed << file.name;
    }
  }
  if (failed.isEmpty() && !folder.isEmpty()) {
    QDir().rmdir(folder);  // only when empty
  }
  if (!failed.isEmpty() && error != nullptr) {
    *error = QStringLiteral("could not delete %1").arg(failed.join(QStringLiteral(", ")));
  }
  return failed.isEmpty();
}

std::shared_ptr<const OpenFontIndex> OpenFontIndex::load(QString* error) {
  QFile file(QDir(open_font_index_folder()).filePath(open_font_index_files().front().name));
  if (open_font_index_folder().isEmpty() || !file.open(QIODevice::ReadOnly)) {
    if (error != nullptr) {
      *error = QStringLiteral("cannot read %1").arg(file.fileName());
    }
    return nullptr;
  }
  return from_bytes(file.readAll(), error);
}

std::shared_ptr<const OpenFontIndex> OpenFontIndex::from_bytes(QByteArray bytes, QString* error) {
  auto header = patchy::read_font_index_header(
      {reinterpret_cast<const std::uint8_t*>(bytes.constData()), static_cast<std::size_t>(bytes.size())});
  if (!header.has_value()) {
    if (error != nullptr) {
      *error = QStringLiteral("not a whole font index");
    }
    return nullptr;
  }
  std::shared_ptr<OpenFontIndex> index(new OpenFontIndex);
  index->bytes_ = std::move(bytes);
  index->header_ = std::move(*header);
  return index;
}

std::vector<std::uint8_t> OpenFontIndex::raw_block(std::size_t index) const {
  const auto& block = header_.blocks[index];
  std::vector<std::uint8_t> raw(block.raw_size);
  const auto produced =
      ZSTD_decompress(raw.data(), raw.size(), bytes_.constData() + block.offset, block.packed_size);
  return ZSTD_isError(produced) != 0U || produced != raw.size() ? std::vector<std::uint8_t>{} : raw;
}

FontMatchOutcome OpenFontIndex::match(const FontMatchRequest& request, const std::atomic<bool>& cancel,
                                      const std::function<void(int, int)>& progress,
                                      const std::function<void()>& pump) const {
  FontMatchOutcome outcome;
  const auto text = index_text(request.text);
  if (!patchy::font_index_can_compose(text)) {
    return outcome;
  }
  const auto target = prepare_font_match_target(request, outcome.error);
  if (!target.has_value()) {
    return outcome;
  }
  QSet<QString> installed;
  for (const auto& face : request.faces) {
    installed.insert(face_key(face.family, face.style));
  }
  QSet<QString> wanted;
  for (const auto& family : request.open_families.value_or(QStringList())) {
    wanted.insert(family.trimmed().toCaseFolded());
  }
  // Added already under a name of its own ("Fjord" for Fjord One): drawn from the font too.
  const auto added_folders = user_fonts::registered_open_font_folders();
  QSet<QString> added;
  if (!added_folders.isEmpty()) {
    for (const auto& family : open_fonts::catalog()) {
      if (added_folders.contains(family.folder) &&
          user_fonts::open_font_listed_family(family.folder).compare(family.family, Qt::CaseInsensitive) != 0) {
        added.insert(family.family.toCaseFolded());
      }
    }
  }
  const auto keep = static_cast<std::size_t>(std::max(1, request.max_results));
  struct BlockResult {
    std::vector<Scored> best;
    int tried = 0;
    int missing = 0;
    bool damaged = false;
  };
  std::vector<BlockResult> results(header_.blocks.size());
  std::atomic<std::size_t> next{0};
  std::atomic<int> done{0};
  const auto closer = [](const Scored& a, const Scored& b) {
    return a.candidate.cost != b.candidate.cost ? a.candidate.cost < b.candidate.cost : a.order < b.order;
  };
  const auto work = [&] {
    for (auto index = next.fetch_add(1); index < results.size() && !cancel.load(std::memory_order_relaxed);
         index = next.fetch_add(1)) {
      auto& result = results[index];
      const auto raw = raw_block(index);
      const auto styles = patchy::read_font_index_block(raw);
      result.damaged = styles.empty();
      std::string_view family;
      bool skip_family = false;
      std::size_t family_order = 0;
      for (std::size_t i = 0; i < styles.size() && !cancel.load(std::memory_order_relaxed); ++i) {
        const auto& style = styles[i];
        if (progress) {
          progress(done.fetch_add(1) + 1, header_.styles);
        }
        if (i == 0 || style.family != family) {
          family = style.family;
          family_order = index * 100000U + i;
          const auto key = text_of(family).toCaseFolded();
          // A placeholder, barcode or symbol face is no candidate (docs/font-matching.md, "Fonts left out").
          skip_family = added.contains(key) || (request.open_families.has_value() && !wanted.contains(key)) ||
                        patchy::font_match_family_draws_no_letters(family);
        }
        if (skip_family || installed.contains(face_key(text_of(family), text_of(style.name)))) {
          continue;
        }
        const auto found = patchy::score_font_index_style(style, header_.pixels_per_em, text, *target, request.settings,
                                                          font_match_tracking_values());
        if (!found.has_value()) {
          ++result.missing;
          continue;
        }
        ++result.tried;
        if (request.one_open_style_per_family) {
          // A family's styles follow one another in one block.
          const auto same = std::find_if(result.best.begin(), result.best.end(), [&](const Scored& other) {
            return other.family_order == family_order;
          });
          if (same != result.best.end()) {
            if (same->candidate.cost <= found->cost) {
              continue;
            }
            result.best.erase(same);
          }
        }
        Scored scored{{}, index * 100000U + i, family_order};
        scored.candidate.family = text_of(style.family);
        scored.candidate.style = text_of(style.name);
        scored.candidate.cost = found->cost;
        scored.candidate.pixel_size = found->em_pixels;
        scored.candidate.tracking = found->tracking;
        scored.candidate.open_font_block = static_cast<int>(index);
        result.best.insert(std::upper_bound(result.best.begin(), result.best.end(), scored, closer), scored);
        if (result.best.size() > keep) {
          result.best.pop_back();
        }
      }
    }
  };
  std::vector<std::future<void>> workers;
  if constexpr (!kBackgroundWorkRunsInline) {
    const int count = std::clamp(QThread::idealThreadCount() - 1, 1, 16);
    for (int i = 0; i < count; ++i) {
      workers.push_back(launch_async(work));
    }
  } else {
    work();
  }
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
  std::vector<Scored> all;
  for (auto& result : results) {
    if (result.damaged) {
      outcome.error = QObject::tr("The Google Fonts list is damaged. Delete it and download it again.");
      return outcome;
    }
    outcome.faces_tried += result.tried;
    outcome.faces_skipped += result.missing;
    all.insert(all.end(), std::make_move_iterator(result.best.begin()), std::make_move_iterator(result.best.end()));
  }
  std::stable_sort(all.begin(), all.end(), closer);
  if (all.size() > keep) {
    all.resize(keep);
  }
  for (auto& scored : all) {
    outcome.candidates.push_back(std::move(scored.candidate));
  }
  return outcome;
}

std::vector<std::optional<patchy::FontMatchInk>> OpenFontIndex::draw(const std::vector<FontMatchCandidate>& candidates,
                                                                     const QString& text, int height) const {
  std::vector<std::optional<patchy::FontMatchInk>> drawn(candidates.size());
  const auto line = index_text(text);
  std::set<int> blocks;
  for (const auto& candidate : candidates) {
    if (candidate.is_open_font() && candidate.open_font_block < static_cast<int>(header_.blocks.size())) {
      blocks.insert(candidate.open_font_block);
    }
  }
  for (const int block : blocks) {  // each is unpacked once
    const auto raw = raw_block(static_cast<std::size_t>(block));
    const auto styles = patchy::read_font_index_block(raw);
    for (std::size_t i = 0; i < candidates.size(); ++i) {
      const auto& candidate = candidates[i];
      if (candidate.open_font_block != block) {
        continue;
      }
      const auto family = candidate.family.toUtf8().toStdString();
      const auto name = candidate.style.toUtf8().toStdString();
      const auto style = std::find_if(styles.begin(), styles.end(), [&](const patchy::FontIndexStyle& each) {
        return each.family == family && each.name == name;
      });
      if (style != styles.end()) {
        drawn[i] = patchy::draw_font_index_line(*style, header_.pixels_per_em, line, candidate.tracking, height);
      }
    }
  }
  return drawn;
}

FontMatchOutcome merge_font_matches(FontMatchOutcome installed, FontMatchOutcome open, int max_results,
                                    int keep_installed) {
  FontMatchOutcome merged = std::move(installed);
  merged.candidates.insert(merged.candidates.end(), std::make_move_iterator(open.candidates.begin()),
                           std::make_move_iterator(open.candidates.end()));
  // Stable: an installed font comes before an open one that is exactly as close.
  std::stable_sort(merged.candidates.begin(), merged.candidates.end(),
                   [](const FontMatchCandidate& a, const FontMatchCandidate& b) { return a.cost < b.cost; });
  if (const auto most = static_cast<std::size_t>(std::max(1, max_results)); merged.candidates.size() > most) {
    const auto is_installed = [](const FontMatchCandidate& candidate) { return !candidate.is_open_font(); };
    const auto cut = merged.candidates.begin() + static_cast<std::ptrdiff_t>(most);
    auto missing = keep_installed - static_cast<int>(std::count_if(merged.candidates.begin(), cut, is_installed));
    // Whatever was cut is further away than all that stayed, so it joins at the end in order.
    std::vector<FontMatchCandidate> kept;
    for (auto it = cut; it != merged.candidates.end() && missing > 0; ++it) {
      if (is_installed(*it)) {
        kept.push_back(*it);
        --missing;
      }
    }
    merged.candidates.resize(most);
    for (std::size_t i = merged.candidates.size(), drop = kept.size(); i > 0 && drop > 0; --i) {
      if (merged.candidates[i - 1].is_open_font()) {
        merged.candidates.erase(merged.candidates.begin() + static_cast<std::ptrdiff_t>(i - 1));
        --drop;
      }
    }
    merged.candidates.insert(merged.candidates.end(), kept.begin(), kept.end());
    merged.candidates.resize(std::min(merged.candidates.size(), most));
  }
  merged.faces_tried += open.faces_tried;
  merged.faces_skipped += open.faces_skipped;
  merged.cancelled = merged.cancelled || open.cancelled;
  if (merged.error.isEmpty()) {
    merged.error = open.error;
  }
  return merged;
}

void set_open_font_index_files_for_testing(std::vector<DownloadableModelFile> files) {
  testing_files() = std::move(files);
}

}  // namespace patchy::ui
