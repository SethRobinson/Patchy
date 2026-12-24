// The Home Screen's header layout and its Recent Files grid view with thumbnails (GitHub
// issue 750; docs/ui-conventions-menus.md, "Recent file thumbnails"), the buttons beside the
// header, the chrome it hides and Tab on it (the issue's follow-up; docs/screen-modes.md).

#include "app_shell_test_support.hpp"
#include "test_harness.hpp"
#include "ui_test_groups.hpp"

#include "core/document.hpp"
#include "core/pdf_encrypted_fixture.hpp"
#include "formats/format_registry.hpp"
#include "formats/jpeg_deep_reader.hpp"
#include "formats/metadata/iptc_iim.hpp"
#include "formats/ora_document_io.hpp"
#include "formats/xcf_document_io.hpp"
#include "local_psd_fixtures.hpp"
#include "psd/psd_document_io.hpp"
#include "psd/psd_tiff.hpp"
#include "patchy_version.hpp"
#include "ui/app_settings.hpp"
#include "ui/background_workers.hpp"
#include "ui/build_info.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/image_document_io.hpp"
#include "ui/main_window.hpp"
#include "ui/network_mounts.hpp"
#include "ui/network_probe.hpp"
#include "ui/qt_paths.hpp"
#include "ui/recent_file_list.hpp"
#include "ui/recent_thumbnail_sources.hpp"
#include "ui/recent_thumbnails.hpp"
#include "ui/start_panel.hpp"
#include "ui/theme_palette.hpp"
#include "ui/tiff_jpeg_reader.hpp"
#include "ui/transparency_checkerboard.hpp"
#include "ui/ui_text_size.hpp"
#include "ui_test_access.hpp"
#include "ui_test_support.hpp"
#include "unicode_path_names.hpp"

#include <QAccessible>
#include <QAction>
#include <QApplication>
#include <QBuffer>
#include <QByteArray>
#include <QCheckBox>
#include <QComboBox>
#include <QColor>
#include <QContextMenuEvent>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFontInfo>
#include <QFontMetrics>
#include <QHelpEvent>
#include <QImage>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QListWidget>
#include <QMap>
#include <QMarginsF>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPageSize>
#include <QPainter>
#include <QPdfWriter>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QStatusBar>
#include <QTabWidget>
#include <QTest>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QToolTip>

#ifdef Q_OS_WIN
#include <fcntl.h>
#include <io.h>
#include <share.h>
#include <sys/stat.h>
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using patchy::ui::kRecentPathRole;
using patchy::ui::MainWindow;
using patchy::ui::MainWindowTestAccess;
using patchy::ui::RecentFileList;
using patchy::ui::RecentThumbnailCache;
using patchy::ui::RecentThumbnailReason;
using patchy::ui::RecentThumbnailState;
using patchy::ui::StartPanel;

QString q(std::u8string_view text) {
  return QString::fromUtf8(reinterpret_cast<const char*>(text.data()), static_cast<qsizetype>(text.size()));
}

// Sets an environment variable for the scope and puts the old value back.
class EnvironmentGuard {
 public:
  EnvironmentGuard(const char* name, const QString& value)
      : name_(name), had_(qEnvironmentVariableIsSet(name)), old_(qEnvironmentVariable(name)) {
    set(value);
  }
  ~EnvironmentGuard() {
    if (had_) {
      set(old_);
    } else {
      qunsetenv(name_);
    }
  }
  EnvironmentGuard(const EnvironmentGuard&) = delete;
  EnvironmentGuard& operator=(const EnvironmentGuard&) = delete;

 private:
  // qputenv hands Windows the bytes as the process's 8-bit code page, which cannot hold a
  // Japanese or emoji folder name; the wide call can, and qEnvironmentVariable reads it back.
  void set(const QString& value) {
#ifdef Q_OS_WIN
    _wputenv_s(reinterpret_cast<const wchar_t*>(QString::fromLatin1(name_).utf16()),
               reinterpret_cast<const wchar_t*>(value.utf16()));
#else
    qputenv(name_, value.toUtf8());
#endif
  }

  const char* name_;
  bool had_;
  QString old_;
};

// The grid setting, the recent list and (for a test that needs its own) the thumbnail folder,
// all put back at the end of the scope.
struct GridTestSettings {
  patchy::test::ui::SettingsValueRestorer recent{QStringLiteral("recentFiles")};
  patchy::test::ui::SettingsValueRestorer folders{QStringLiteral("recentFolders")};
  patchy::test::ui::SettingsValueRestorer grid{QStringLiteral("startPanel/recentFilesGridView")};

  void set_recent(const QStringList& paths) {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("recentFiles"), paths);
    settings.sync();
  }
  void set_grid(bool on) {
    patchy::ui::set_stored_start_panel_recent_grid_view(on);
    patchy::ui::app_settings().sync();
  }
};

QString scratch_file(const QString& name) {
  patchy::test::ui::ensure_artifact_dir();
  const QDir dir(QStringLiteral("test-artifacts/start-panel-grid"));
  CHECK(QDir().mkpath(dir.absolutePath()));
  return QFileInfo(dir.filePath(name)).absoluteFilePath();
}

QString write_png(const QString& path, QColor color, QSize size = QSize(320, 200)) {
  QImage image(size, QImage::Format_RGB32);
  image.fill(color);
  CHECK(image.save(path, "PNG"));
  return path;
}

void put_u32(QByteArray& bytes, quint32 value) {
  bytes.append(static_cast<char>(value >> 24));
  bytes.append(static_cast<char>(value >> 16));
  bytes.append(static_cast<char>(value >> 8));
  bytes.append(static_cast<char>(value));
}

void put_u16(QByteArray& bytes, quint16 value) {
  bytes.append(static_cast<char>(value >> 8));
  bytes.append(static_cast<char>(value));
}

// The front of a PSD, which is all the thumbnail reader looks at: the header, an empty color
// mode section and an image-resource section holding one JPEG thumbnail (resource 1036). The
// layer and image data a real file continues with are left out on purpose: reading this
// file's picture must never need them.
QString write_psd_with_thumbnail(const QString& path, QColor color) {
  QImage thumbnail(64, 48, QImage::Format_RGB32);
  thumbnail.fill(color);
  QByteArray jpeg;
  {
    QBuffer buffer(&jpeg);
    CHECK(buffer.open(QIODevice::WriteOnly));
    CHECK(thumbnail.save(&buffer, "JPG", 95));
  }
  QByteArray resource;
  put_u32(resource, 1);  // kJpegRGB
  put_u32(resource, 64);
  put_u32(resource, 48);
  put_u32(resource, 64 * 3);
  put_u32(resource, 64 * 3 * 48);
  put_u32(resource, static_cast<quint32>(jpeg.size()));
  put_u16(resource, 24);
  put_u16(resource, 1);
  resource.append(jpeg);
  patchy::metadata::IrbResource block;
  block.id = patchy::metadata::psd_resource::kThumbnail;
  block.data.assign(reinterpret_cast<const std::uint8_t*>(resource.constData()),
                    reinterpret_cast<const std::uint8_t*>(resource.constData()) + resource.size());
  const auto irb = patchy::metadata::write_irb({block});

  QByteArray file("8BPS");
  put_u16(file, 1);
  file.append(QByteArray(6, '\0'));
  put_u16(file, 3);     // channels
  put_u32(file, 2000);  // height
  put_u32(file, 3000);  // width
  put_u16(file, 8);
  put_u16(file, 3);  // RGB
  put_u32(file, 0);  // color mode data
  put_u32(file, static_cast<quint32>(irb.size()));
  file.append(reinterpret_cast<const char*>(irb.data()), static_cast<qsizetype>(irb.size()));
  QFile out(path);
  CHECK(out.open(QIODevice::WriteOnly));
  CHECK(out.write(file) == file.size());
  return path;
}

bool near_color(QColor actual, QColor expected, int tolerance = 12) {
  return std::abs(actual.red() - expected.red()) <= tolerance &&
         std::abs(actual.green() - expected.green()) <= tolerance &&
         std::abs(actual.blue() - expected.blue()) <= tolerance;
}

QColor center_color(const QImage& image) {
  return image.pixelColor(image.width() / 2, image.height() / 2);
}

// Waits for the worker's answer for `path` (asking for it first, as a painted cell does).
RecentThumbnailState settled_state(RecentThumbnailCache& cache, const QString& path) {
  cache.request(path);
  CHECK(patchy::test::ui::process_events_until(
      [&] {
        const auto state = cache.state(path);
        return state == RecentThumbnailState::ready || state == RecentThumbnailState::unavailable;
      },
      8000));
  return cache.state(path);
}

bool wait_until_idle(RecentThumbnailCache& cache) {
  return patchy::test::ui::process_events_until([&] { return !cache.busy(); }, 8000);
}

struct PanelParts {
  StartPanel* panel{nullptr};
  RecentFileList* list{nullptr};
  QLineEdit* filter{nullptr};
  QToolButton* list_button{nullptr};
  QToolButton* grid_button{nullptr};
  QTabWidget* tabs{nullptr};
};

PanelParts panel_parts(MainWindow& window) {
  PanelParts parts;
  parts.panel = window.findChild<StartPanel*>(QStringLiteral("startPanel"));
  parts.list = dynamic_cast<RecentFileList*>(window.findChild<QListWidget*>(QStringLiteral("startPanelRecentList")));
  parts.filter = window.findChild<QLineEdit*>(QStringLiteral("startPanelRecentFilterEdit"));
  parts.list_button = window.findChild<QToolButton*>(QStringLiteral("startPanelRecentListViewButton"));
  parts.grid_button = window.findChild<QToolButton*>(QStringLiteral("startPanelRecentGridViewButton"));
  parts.tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  CHECK(parts.panel != nullptr && parts.list != nullptr && parts.filter != nullptr);
  CHECK(parts.list_button != nullptr && parts.grid_button != nullptr && parts.tabs != nullptr);
  return parts;
}

void click(QWidget& widget, QPoint position) {
  using patchy::test::ui::send_mouse;
  send_mouse(widget, QEvent::MouseButtonPress, position, Qt::LeftButton, Qt::LeftButton);
  send_mouse(widget, QEvent::MouseButtonRelease, position, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
}

bool all_thumbnails_settled(PanelParts& parts) {
  return patchy::test::ui::process_events_until(
      [&] {
        // A cell asks for its picture when it is painted; keep the paints coming.
        parts.list->viewport()->repaint();
        for (int row = 0; row < parts.list->count(); ++row) {
          const auto path = parts.list->item(row)->data(kRecentPathRole).toString();
          const auto state = parts.panel->recent_thumbnails().state(path);
          if (!path.isEmpty() && parts.list->viewport()->rect().intersects(parts.list->visualItemRect(parts.list->item(row))) &&
              state != RecentThumbnailState::ready && state != RecentThumbnailState::unavailable) {
            return false;
          }
        }
        return true;
      },
      8000);
}

// --- Files and checks for the pictures of the kinds a reader opens ---------------------------

QString marker_file(const QString& path) {
  auto file = patchy::ui::recent_thumbnail_cache_file(path);
  CHECK(file.endsWith(QStringLiteral(".png")));
  file.chop(4);
  return file + QStringLiteral(".none");
}

QByteArray read_bytes(const QString& path) {
  QFile file(path);
  CHECK(file.open(QIODevice::ReadOnly));
  return file.readAll();
}

QString write_bytes(const QString& path, const QByteArray& bytes) {
  QFile file(path);
  CHECK(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
  CHECK(file.write(bytes) == bytes.size());
  return path;
}

QString write_bytes(const QString& path, const std::vector<std::uint8_t>& bytes) {
  return write_bytes(path, QByteArray(reinterpret_cast<const char*>(bytes.data()), static_cast<qsizetype>(bytes.size())));
}

std::vector<std::uint8_t> to_vector(const QByteArray& bytes) {
  return {reinterpret_cast<const std::uint8_t*>(bytes.constData()),
          reinterpret_cast<const std::uint8_t*>(bytes.constData()) + bytes.size()};
}

QByteArray png_bytes(QColor color, QSize size) {
  QImage image(size, QImage::Format_RGB32);
  image.fill(color);
  QByteArray bytes;
  QBuffer buffer(&bytes);
  CHECK(buffer.open(QIODevice::WriteOnly));
  CHECK(image.save(&buffer, "PNG"));
  return bytes;
}

QByteArray jpeg_bytes(QColor color, QSize size) {
  QImage image(size, QImage::Format_RGB32);
  image.fill(color);
  QByteArray bytes;
  QBuffer buffer(&bytes);
  CHECK(buffer.open(QIODevice::WriteOnly));
  CHECK(image.save(&buffer, "JPG", 95));
  return bytes;
}

// A committed fixture copied under `name` into the test's own folder.
QString copy_fixture(std::string_view format_dir, std::string_view fixture, const QString& target) {
  const auto source = patchy::ui::to_qstring(patchy::test::committed_format_fixture_path(format_dir, fixture));
  CHECK(QFileInfo::exists(source));
  QFile::remove(target);
  CHECK(QFile::copy(source, target));
  return target;
}

// The canvas of a file as Patchy's own reader opens it.
QSize reader_canvas(const QString& path, const char* extension) {
  const auto* handler = patchy::builtin_format_registry().find_by_extension(extension);
  CHECK(handler != nullptr);
  const auto bytes = to_vector(read_bytes(path));
  const auto document = handler->read(bytes).document;
  return {document.width(), document.height()};
}

bool has_visible_pixel(const QImage& image) {
  const auto pixels = image.convertToFormat(QImage::Format_RGBA8888);
  for (int y = 0; y < pixels.height(); ++y) {
    const auto* row = pixels.constScanLine(y);
    for (int x = 0; x < pixels.width(); ++x) {
      if (row[4 * x + 3] != 0) {
        return true;
      }
    }
  }
  return false;
}

bool same_shape(QSize picture, QSize canvas) {
  if (picture.isEmpty() || canvas.isEmpty()) {
    return false;
  }
  const double difference = std::abs(static_cast<double>(picture.width()) * canvas.height() -
                                     static_cast<double>(picture.height()) * canvas.width());
  // A stored side is rounded to a whole pixel: one pixel of the short side at most.
  return difference <= static_cast<double>(std::max(canvas.width(), canvas.height())) * 1.5;
}

// The stored picture of `path`, checked: made, at most the stored size, shaped like `canvas`
// (an empty `canvas` skips that), with something in it.
QImage stored_picture(RecentThumbnailCache& cache, const QString& path, QSize canvas) {
  if (settled_state(cache, path) != RecentThumbnailState::ready) {
    std::cerr << "no picture for " << path.toStdString() << std::endl;
    CHECK(false);
  }
  CHECK(cache.image(path) != nullptr);
  CHECK(wait_until_idle(cache));
  QImage stored;
  CHECK(stored.load(patchy::ui::recent_thumbnail_cache_file(path), "PNG"));
  CHECK(stored.width() <= patchy::ui::kRecentThumbnailStoredSide);
  CHECK(stored.height() <= patchy::ui::kRecentThumbnailStoredSide);
  if (!canvas.isEmpty() && !same_shape(stored.size(), canvas)) {
    std::cerr << "picture of " << path.toStdString() << " is " << stored.width() << " x " << stored.height()
              << " for a canvas of " << canvas.width() << " x " << canvas.height() << std::endl;
    CHECK(false);
  }
  CHECK(has_visible_pixel(stored));
  CHECK(!QFileInfo::exists(marker_file(path)));
  return stored;
}

QString fresh_cache_dir(const QString& name) {
  const auto cache_dir = scratch_file(name);
  if (QFileInfo::exists(cache_dir)) {
    CHECK(patchy::test::ui::remove_test_scratch_dir(cache_dir));
  }
  return cache_dir;
}

// A zip holding `entries` after the stored "mimetype" entry the OpenRaster and Krita sniffers
// look for.
QString write_container(const QString& path, const char* mime_type,
                        std::vector<patchy::ora::detail::ZipEntry> entries) {
  std::vector<patchy::ora::detail::ZipEntry> all;
  all.push_back({"mimetype", to_vector(QByteArray(mime_type)), false});
  for (auto& entry : entries) {
    all.push_back(std::move(entry));
  }
  return write_bytes(path, patchy::ora::detail::zip_archive(all));
}

#ifdef PATCHY_HAVE_QT_PDF
// A PDF of 2:1 pages, each filled with one color.
QString write_pdf(const QString& path, const std::vector<QColor>& pages) {
  QFile::remove(path);
  QPdfWriter writer(path);
  writer.setPageSize(QPageSize(QSizeF(400, 200), QPageSize::Point));
  writer.setPageMargins(QMarginsF(0, 0, 0, 0));
  QPainter painter(&writer);
  for (std::size_t index = 0; index < pages.size(); ++index) {
    if (index > 0) {
      CHECK(writer.newPage());
    }
    painter.fillRect(QRect(0, 0, writer.width(), writer.height()), pages[index]);
  }
  painter.end();
  CHECK(QFileInfo(path).size() > 0);
  return path;
}
#endif

// `text` as a one-member gzip stream (an .svgz). The checksum is left zero: nothing here reads it.
QByteArray gzip_bytes(const QByteArray& text) {
  const auto zlib = qCompress(text, 9);  // 4 bytes of length, a 2-byte zlib header, deflate data, 4 bytes of Adler-32
  QByteArray gz = QByteArray::fromHex("1f8b0800000000000003");
  gz.append(zlib.mid(6, zlib.size() - 10));
  gz.append(QByteArray(4, '\0'));
  const auto size = static_cast<quint32>(text.size());
  for (int shift = 0; shift < 32; shift += 8) {
    gz.append(static_cast<char>((size >> shift) & 0xFFU));
  }
  return gz;
}

// --- Header layout (part A of GitHub issue 750) -------------------------------------------

// A rich-text label as it is shown: its plain text, and each link's address with the text it
// covers.
struct RenderedLabel {
  QString plain;
  QMap<QString, QString> links;  // address -> linked text
};

RenderedLabel rendered_label(const QLabel& label) {
  QTextDocument document;
  document.setHtml(label.text());
  RenderedLabel rendered;
  rendered.plain = document.toPlainText();
  for (auto block = document.begin(); block != document.end(); block = block.next()) {
    for (auto fragment = block.begin(); !fragment.atEnd(); ++fragment) {
      const auto format = fragment.fragment().charFormat();
      if (format.isAnchor()) {
        rendered.links[format.anchorHref()] += fragment.fragment().text();
      }
    }
  }
  return rendered;
}

void ui_start_panel_tagline_takes_one_line_and_wraps_when_narrow() {
  using namespace patchy::test::ui;
  MainWindow window;
  show_window_empty(window);
  window.resize(1280, 860);
  QApplication::processEvents();

  auto* panel = window.findChild<StartPanel*>(QStringLiteral("startPanel"));
  auto* column = window.findChild<QWidget*>(QStringLiteral("startPanelColumn"));
  auto* title = window.findChild<QLabel*>(QStringLiteral("startPanelTitle"));
  auto* tagline = window.findChild<QLabel*>(QStringLiteral("startPanelTagline"));
  auto* credit = window.findChild<QLabel*>(QStringLiteral("startPanelCredit"));
  auto* version = window.findChild<QLabel*>(QStringLiteral("startPanelVersion"));
  auto* new_button = window.findChild<QWidget*>(QStringLiteral("startPanelNewButton"));
  CHECK(panel != nullptr && column != nullptr && title != nullptr && tagline != nullptr);
  CHECK(credit != nullptr && version != nullptr && new_button != nullptr);
  const auto links = panel->findChildren<QLabel*>(QStringLiteral("startPanelHome"));
  CHECK(links.size() == 1);
  auto* github = links.front();
  CHECK(panel->findChildren<QLabel*>(QStringLiteral("startPanelCredit")).size() == 1);
  // The drop hint is gone (dropping still works: ui_drop_* cover it).
  CHECK(window.findChild<QLabel*>(QStringLiteral("startPanelHint")) == nullptr);

  const auto top_in_panel = [panel](const QWidget* widget) { return widget->mapTo(panel, QPoint(0, 0)).y(); };
  const auto bottom_in_panel = [panel](const QWidget* widget) {
    return widget->mapTo(panel, QPoint(0, widget->height())).y();
  };

  // One line each, in a window with room: the title and the tagline.
  const int tagline_line = QFontMetrics(tagline->font()).horizontalAdvance(tagline->text());
  const int title_line = QFontMetrics(title->font()).horizontalAdvance(title->text());
  std::cout << "[i750] wide window: column " << column->width() << " px, tagline text " << tagline_line
            << " px in a label " << tagline->width() << " x " << tagline->height() << " px, title text " << title_line
            << " px in a label " << title->width() << " x " << title->height() << " px\n";
  CHECK(tagline->width() >= tagline_line);
  CHECK(tagline->height() < 2 * QFontMetrics(tagline->font()).lineSpacing());
  CHECK(title->width() >= title_line);
  CHECK(title->height() < 2 * QFontMetrics(title->font()).lineSpacing());

  // Order down the header: title, version, tagline, the credit line. The buttons stand in a
  // column to the right of all of it (ui_start_panel_buttons_beside_header_or_under_it).
  CHECK(bottom_in_panel(title) <= top_in_panel(version));
  CHECK(bottom_in_panel(version) <= top_in_panel(tagline));
  CHECK(bottom_in_panel(tagline) <= top_in_panel(credit));
  CHECK(panel->buttons_beside_header());
  const auto right_in_panel = [panel](const QWidget* widget) { return widget->mapTo(panel, QPoint(widget->width(), 0)).x(); };
  CHECK(right_in_panel(github) <= new_button->mapTo(panel, QPoint(0, 0)).x());
  CHECK(right_in_panel(tagline) <= new_button->mapTo(panel, QPoint(0, 0)).x());
  CHECK(column->isAncestorOf(credit) && column->isAncestorOf(github));

  // The version and build date sit directly under the title (Seth, November 26, 2026): in the
  // header's text block, left edge on the title's, one line, close under the title and well
  // clear of nothing else, smaller than the title and larger than the tagline.
  const auto left_in_panel = [panel](const QWidget* widget) { return widget->mapTo(panel, QPoint(0, 0)).x(); };
  CHECK(column->isAncestorOf(version));
  CHECK(version->parentWidget() == title->parentWidget());
  CHECK(version->text() == QStringLiteral("Version %1 (built %2)")
                               .arg(QStringLiteral(PATCHY_VERSION), patchy::ui::build_timestamp_text()));
  CHECK(left_in_panel(version) == left_in_panel(title));
  CHECK(left_in_panel(version) == left_in_panel(tagline));
  const int version_line = QFontMetrics(version->font()).horizontalAdvance(version->text());
  std::cout << "[i750] version line: text " << version_line << " px in a label " << version->width() << " x "
            << version->height() << " px, " << top_in_panel(version) - bottom_in_panel(title)
            << " px under the title, " << top_in_panel(tagline) - bottom_in_panel(version) << " px over the tagline\n";
  CHECK(version->width() >= version_line);
  CHECK(version->height() < 2 * QFontMetrics(version->font()).lineSpacing());
  CHECK(top_in_panel(version) - bottom_in_panel(title) <= 8);
  CHECK(QFontInfo(version->font()).pixelSize() < QFontInfo(title->font()).pixelSize());
  CHECK(QFontInfo(version->font()).pixelSize() > QFontInfo(tagline->font()).pixelSize());
  CHECK(version->toolTip().isEmpty());
  // Nothing but the update status is left at the bottom of the panel, and that is hidden.
  auto* status = window.findChild<QLabel*>(QStringLiteral("startPanelUpdateStatus"));
  CHECK(status != nullptr && !status->isVisible());
  CHECK(!column->isAncestorOf(status));

  // The credit line (Seth, November 2026) reads
  //   Created by Seth A. Robinson (rtsoft.com)   GitHub: SethRobinson/Patchy
  // The name is plain text; the website and the repository are the line's two links.
  const auto credit_shown = rendered_label(*credit);
  const auto github_shown = rendered_label(*github);
  CHECK(credit_shown.plain == QStringLiteral("Created by Seth A. Robinson (rtsoft.com)"));
  CHECK(github_shown.plain == QStringLiteral("GitHub: SethRobinson/Patchy"));
  CHECK(credit_shown.links.size() == 1);
  CHECK(credit_shown.links.value(QStringLiteral("https://rtsoft.com")) == QStringLiteral("rtsoft.com"));
  CHECK(github_shown.links.size() == 1);
  CHECK(github_shown.links.value(QStringLiteral("https://github.com/SethRobinson/Patchy")) ==
        QStringLiteral("SethRobinson/Patchy"));
  {
    // No link anywhere on the name, and none to the GitHub profile on this screen.
    QTextDocument document;
    document.setHtml(credit->text());
    const auto name_at = document.toPlainText().indexOf(QStringLiteral("Seth A. Robinson"));
    CHECK(name_at >= 0);
    for (int offset = 0; offset < QStringLiteral("Seth A. Robinson").size(); ++offset) {
      QTextCursor cursor(&document);
      cursor.setPosition(name_at + offset + 1);
      CHECK(!cursor.charFormat().isAnchor());
    }
    CHECK(!credit->text().contains(QStringLiteral("github.com/SethRobinson\"")));
    CHECK(!github->text().contains(QStringLiteral("github.com/SethRobinson\"")));
  }
  CHECK(credit->toolTip().isEmpty() && github->toolTip().isEmpty());
  for (const auto* label : {credit, github}) {
    CHECK(label->textFormat() == Qt::RichText);
    CHECK(label->openExternalLinks());
    CHECK(label->textInteractionFlags().testFlag(Qt::LinksAccessibleByMouse));
    CHECK(label->textInteractionFlags().testFlag(Qt::LinksAccessibleByKeyboard));
    CHECK(!label->text().contains(QStringLiteral("@link_text")));  // the theme's link color is filled in
  }
#if QT_CONFIG(accessibility)
  // Assistive technology reads each part as it is shown.
  for (const auto& [label, shown] : {std::pair{credit, credit_shown.plain}, std::pair{github, github_shown.plain}}) {
    auto* accessible = QAccessible::queryAccessibleInterface(label);
    CHECK(accessible != nullptr);
    CHECK(accessible->text(QAccessible::Name) == shown);
  }
#endif

  // One line while there is room: the credit, a clear gap, the repository, both whole.
  const int credit_line = credit->sizeHint().width();
  const int github_line = github->sizeHint().width();
  const int gap = github->mapTo(panel, QPoint(0, 0)).x() - credit->mapTo(panel, QPoint(credit->width(), 0)).x();
  std::cout << "[i750] credit line: credit " << credit_line << " px, gap " << gap << " px, repository " << github_line
            << " px, row " << credit->parentWidget()->width() << " px\n";
  CHECK(top_in_panel(credit) == top_in_panel(github));
  CHECK(gap >= 10 && gap <= 24);
  CHECK(credit->width() >= credit_line && github->width() >= github_line);
  CHECK(credit->height() < 2 * QFontMetrics(credit->font()).lineSpacing());
  CHECK(clipped_labels(*panel).isEmpty());
  // The block stays compact and centered, and the header rows keep one left edge.
  CHECK(column->width() <= patchy::ui::ui_text_length(560) + 28 + new_button->width());
  CHECK(std::abs((column->mapTo(panel, QPoint(0, 0)).x() + column->width() / 2) - panel->width() / 2) <= 1);
  CHECK(credit->mapTo(panel, QPoint(0, 0)).x() == tagline->mapTo(panel, QPoint(0, 0)).x());
  save_widget_artifact("ui_start_panel_header_wide", window);

  // Every part of the line lies inside the row, and the row inside the header: a part wider
  // than its row would be cut by it without the label itself knowing.
  auto* row = credit->parentWidget();
  CHECK(row != nullptr && row == github->parentWidget());
  const auto parts_inside_row = [&] {
    return row->rect().contains(credit->geometry()) && row->rect().contains(github->geometry()) &&
           row->mapTo(column, QPoint(0, 0)).x() >= 0 &&
           row->mapTo(column, QPoint(row->width(), 0)).x() <= column->width() &&
           credit->height() >= credit->heightForWidth(credit->width()) &&
           github->height() >= github->heightForWidth(github->width());
  };
  CHECK(parts_inside_row());

  // The Home Screen hides the panels around it, so the panel is about as wide as the window.
  // These steps size the panel itself: the widths the header had in an 900 and an 800 px
  // window while the panels showed beside it.
  const auto resize_panel = [&](int panel_width) {
    window.resize(window.width() + panel_width - panel->width(), 800);
    QApplication::processEvents();
    QApplication::processEvents();
    std::cout << "[i750] panel " << panel->width() << " px (asked " << panel_width << ")\n";
  };

  // A little less room than the line needs: it folds between its two parts. Two lines, the
  // repository under the credit at the same left edge, each part whole and on one line. The
  // buttons are a row under the header by now.
  resize_panel(483);
  CHECK(!panel->buttons_beside_header());
  std::cout << "[i750] 483 px panel: column " << column->width() << " px, row " << row->width() << " x "
            << row->height() << " px\n";
  CHECK(row->width() < credit_line + gap + github_line);
  CHECK(top_in_panel(github) >= bottom_in_panel(credit));
  CHECK(github->mapTo(panel, QPoint(0, 0)).x() == credit->mapTo(panel, QPoint(0, 0)).x());
  CHECK(credit->width() >= credit_line && github->width() >= github_line);
  CHECK(credit->height() < 2 * QFontMetrics(credit->font()).lineSpacing());
  CHECK(github->height() < 2 * QFontMetrics(github->font()).lineSpacing());
  CHECK(parts_inside_row());
  CHECK(bottom_in_panel(github) <= top_in_panel(new_button));
  CHECK(clipped_labels(*panel).isEmpty());
  save_widget_artifact("ui_start_panel_header_folded", window);

  // A small window: the header narrows with it. The tagline wraps instead of being cut, the
  // credit line folds, a part wider than what is left wraps inside it, and nothing reaches
  // past the panel. (181 px beside the logo.)
  resize_panel(383);
  std::cout << "[i750] small window: panel " << panel->width() << " px, column " << column->width()
            << " px, tagline label " << tagline->width() << " x " << tagline->height() << " px\n";
  CHECK(column->width() <= panel->width());
  CHECK(tagline->width() < tagline_line);
  CHECK(tagline->height() >= 2 * QFontMetrics(tagline->font()).lineSpacing() - 2);
  CHECK(tagline->height() >= tagline->heightForWidth(tagline->width()));
  // The version wraps like the tagline does, whole, still under the title.
  std::cout << "[i750] small window: version label " << version->width() << " x " << version->height() << " px\n";
  CHECK(version->width() < version_line);
  CHECK(version->height() >= version->heightForWidth(version->width()));
  CHECK(version->height() >= 2 * QFontMetrics(version->font()).lineSpacing() - 2);
  CHECK(bottom_in_panel(title) <= top_in_panel(version));
  CHECK(bottom_in_panel(version) <= top_in_panel(tagline));
  for (const auto* label : {static_cast<const QWidget*>(title), static_cast<const QWidget*>(version),
                            static_cast<const QWidget*>(tagline), static_cast<const QWidget*>(credit),
                            static_cast<const QWidget*>(github)}) {
    const int left = label->mapTo(panel, QPoint(0, 0)).x();
    CHECK(left >= 0);
    CHECK(left + label->width() <= panel->width());
  }
  // The repository under the credit at the same left edge, nothing cut by the row.
  std::cout << "[i750] small window: row " << row->width() << " x " << row->height() << " px, credit "
            << credit->width() << " x " << credit->height() << " px, repository " << github->width() << " x "
            << github->height() << " px\n";
  CHECK(top_in_panel(github) >= bottom_in_panel(credit));
  CHECK(github->mapTo(panel, QPoint(0, 0)).x() == credit->mapTo(panel, QPoint(0, 0)).x());
  CHECK(parts_inside_row());
  CHECK(bottom_in_panel(github) <= top_in_panel(new_button));
  CHECK(clipped_labels(*panel).isEmpty());
  save_widget_artifact("ui_start_panel_header_narrow", window);
}

// --- The thumbnail cache --------------------------------------------------------------------

// Whether "//host/share/file" is still a network name once it is spelled as a clean absolute
// path, the way the cache keys it: on Windows it is, elsewhere the doubled slash goes.
bool unc_paths_stay_network() {
  const auto spelled =
      QDir::cleanPath(QFileInfo(QStringLiteral("//patchy-test-host.invalid/share/photo.png")).absoluteFilePath());
  return patchy::ui::path_is_on_network_location(spelled, {});
}

// The tooltip a help event over the picture of `path`'s cell shows.
QString cell_tooltip(PanelParts& parts, const QString& path) {
  for (int row = 0; row < parts.list->count(); ++row) {
    auto* item = parts.list->item(row);
    if (item->data(kRecentPathRole).toString() != path) {
      continue;
    }
    QToolTip::hideText();
    QApplication::processEvents();
    const QPoint at = RecentFileList::grid_picture_rect(parts.list->visualItemRect(item)).center();
    QHelpEvent help(QEvent::ToolTip, at, parts.list->viewport()->mapToGlobal(at));
    QApplication::sendEvent(parts.list->viewport(), &help);
    QApplication::processEvents();
    return QToolTip::isVisible() ? QToolTip::text() : QString();
  }
  CHECK(false);
  return {};
}

void ui_recent_thumbnails_cache_reads_and_writes_unicode_paths() {
  using namespace patchy::test::ui;
  // Unicode in the files' folder, in their names and in the cache folder itself.
  const auto root =
      QFileInfo(patchy::ui::to_qstring(patchy::test::unicode_artifact_dir(u8"recent-thumbnails"))).absoluteFilePath();
  const auto cache_dir = root + QStringLiteral("/") + q(patchy::test::kUnicodeDirName) + QStringLiteral(" cache");
  EnvironmentGuard cache_guard("PATCHY_RECENT_THUMBNAILS_DIR", cache_dir);
  CHECK(patchy::ui::recent_thumbnails_directory() == QDir(cache_dir).absolutePath());

  const std::vector<QColor> colors{QColor(200, 40, 40), QColor(40, 170, 60), QColor(50, 80, 210), QColor(210, 180, 30),
                                   QColor(150, 60, 190)};
  QStringList paths;
  for (std::size_t index = 0; index < patchy::test::kUnicodePathStems.size(); ++index) {
    paths << write_png(root + QLatin1Char('/') + q(patchy::test::kUnicodePathStems[index]) + QStringLiteral(".png"),
                       colors[index], QSize(600, 300));
  }
  const auto psd = write_psd_with_thumbnail(
      root + QLatin1Char('/') + q(patchy::test::kUnicodeCombinedStem) + QStringLiteral(".psd"), QColor(20, 150, 170));

  {
    RecentThumbnailCache cache;
    cache.set_display_box(QSize(120, 84));
    // The box is rounded up to a coarse step, so a growing window reloads pictures rarely.
    const auto box = cache.display_box();
    CHECK(box.width() >= 120 && box.width() < 120 + 48 && box.height() >= 84 && box.height() < 84 + 48);
    for (qsizetype index = 0; index < paths.size(); ++index) {
      CHECK(settled_state(cache, paths[index]) == RecentThumbnailState::ready);
      const auto* image = cache.image(paths[index]);
      CHECK(image != nullptr);
      // Fitted to the display box, aspect kept (600 x 300 is 2:1).
      CHECK(image->width() <= box.width() && image->height() <= box.height());
      CHECK(std::abs(image->width() - 2 * image->height()) <= 2);
      CHECK(near_color(center_color(*image), colors[static_cast<std::size_t>(index)]));

      // One cache file per path, stored at the cache's own size whatever the display box is.
      const auto cache_file = patchy::ui::recent_thumbnail_cache_file(paths[index]);
      CHECK(QFileInfo(cache_file).absolutePath() == QDir(cache_dir).absolutePath());
      QImage stored;
      CHECK(stored.load(cache_file, "PNG"));
      CHECK(stored.width() == patchy::ui::kRecentThumbnailStoredSide);
      CHECK(stored.height() == patchy::ui::kRecentThumbnailStoredSide / 2);
      CHECK(near_color(center_color(stored), colors[static_cast<std::size_t>(index)]));
    }
    // A PSD's picture is its embedded thumbnail, read from the front of the file.
    CHECK(settled_state(cache, psd) == RecentThumbnailState::ready);
    CHECK(near_color(center_color(*cache.image(psd)), QColor(20, 150, 170), 20));
    CHECK(wait_until_idle(cache));

    // The window grew: a picture that was scaled down for the smaller box loads again at the
    // larger one the next time its cell is painted, so it is never drawn enlarged. One that
    // already holds all its stored pixels (the 64 x 48 PSD thumbnail) is left alone.
    const QSize small = cache.image(paths[0])->size();
    cache.set_display_box(QSize(400, 300));
    cache.request(psd);
    CHECK(cache.state(psd) == RecentThumbnailState::ready);
    cache.request(paths[0]);
    CHECK(cache.state(paths[0]) == RecentThumbnailState::pending);
    CHECK(cache.image(paths[0]) != nullptr);  // the old picture stays up meanwhile
    CHECK(process_events_until([&] { return cache.state(paths[0]) == RecentThumbnailState::ready; }, 8000));
    CHECK(cache.image(paths[0])->width() > small.width());
    CHECK(cache.image(paths[0])->width() <= cache.display_box().width());
    CHECK(near_color(center_color(*cache.image(paths[0])), colors[0]));
    // A smaller box again asks for nothing: a larger picture draws down cleanly.
    cache.set_display_box(QSize(120, 84));
    cache.request(paths[0]);
    CHECK(cache.state(paths[0]) == RecentThumbnailState::ready);
    CHECK(wait_until_idle(cache));
  }
  // Nothing but the cache's own files in its folder, no temporary left behind.
  CHECK(QDir(cache_dir).entryList(QDir::Files).size() == paths.size() + 1);

  // A second cache (the next start of Patchy) shows the stored picture without decoding the
  // file again: the cache file is repainted here, and that is what comes back.
  {
    const auto cache_file = patchy::ui::recent_thumbnail_cache_file(paths[0]);
    QImage stored;
    CHECK(stored.load(cache_file, "PNG"));
    QImage repainted = stored.copy();
    repainted.fill(QColor(255, 255, 255));
    for (const auto& key : stored.textKeys()) {
      repainted.setText(key, stored.text(key));
    }
    CHECK(repainted.save(cache_file, "PNG"));
    RecentThumbnailCache cache;
    CHECK(settled_state(cache, paths[0]) == RecentThumbnailState::ready);
    CHECK(near_color(center_color(*cache.image(paths[0])), QColor(255, 255, 255)));
  }

  // A picture stored by the first grid (256 px, marked version 1) is replaced by one of the
  // current size as soon as the file can be read again, in the same cache file.
  {
    const auto cache_file = patchy::ui::recent_thumbnail_cache_file(paths[3]);
    QImage stored;
    CHECK(stored.load(cache_file, "PNG"));
    QImage older = stored.scaled(256, 128);
    older.fill(QColor(90, 90, 90));
    for (const auto& key : stored.textKeys()) {
      older.setText(key, stored.text(key));
    }
    older.setText(QStringLiteral("PatchyThumbnail"), QStringLiteral("1"));
    CHECK(older.save(cache_file, "PNG"));
    RecentThumbnailCache cache;
    CHECK(settled_state(cache, paths[3]) == RecentThumbnailState::ready);
    CHECK(near_color(center_color(*cache.image(paths[3])), colors[3]));
    CHECK(wait_until_idle(cache));
    QImage replaced;
    CHECK(replaced.load(cache_file, "PNG"));
    CHECK(replaced.width() == patchy::ui::kRecentThumbnailStoredSide);
    CHECK(replaced.text(QStringLiteral("PatchyThumbnail")) == QStringLiteral("2"));
    CHECK(QDir(cache_dir).entryList(QDir::Files).size() == paths.size() + 1);
  }
  // A file the worker cannot picture (this one is not a real XCF) keeps the older picture
  // Patchy stored for it: there is nothing to make a new one from until it is opened or saved
  // again. It is marked, so the next start does not read it again, and forgetting the entry
  // deletes the marker with the picture.
  {
    const auto no_preview = root + QStringLiteral("/kept-picture.xcf");
    {
      QFile file(no_preview);
      CHECK(file.open(QIODevice::WriteOnly));
      file.write(QByteArray(600, 'g'));
    }
    QImage composite(400, 200, QImage::Format_RGBA8888);
    composite.fill(QColor(30, 200, 120));
    {
      RecentThumbnailCache cache;
      cache.store(no_preview, composite);
      CHECK(process_events_until([&] { return cache.state(no_preview) == RecentThumbnailState::ready; }, 8000));
      CHECK(wait_until_idle(cache));
    }
    const auto cache_file = patchy::ui::recent_thumbnail_cache_file(no_preview);
    QImage stored;
    CHECK(stored.load(cache_file, "PNG"));
    stored.setText(QStringLiteral("PatchyThumbnail"), QStringLiteral("1"));
    CHECK(stored.save(cache_file, "PNG"));
    {
      RecentThumbnailCache cache;
      CHECK(settled_state(cache, no_preview) == RecentThumbnailState::ready);
      CHECK(near_color(center_color(*cache.image(no_preview)), QColor(30, 200, 120)));
      CHECK(wait_until_idle(cache));
      auto marker = cache_file;
      marker.chop(4);
      marker += QStringLiteral(".none");
      CHECK(QFileInfo::exists(marker));
      cache.forget({no_preview});
      CHECK(wait_until_idle(cache));
      CHECK(!QFileInfo::exists(cache_file));
      CHECK(!QFileInfo::exists(marker));
    }
  }

  // The file changed (another size on disk): its stored picture no longer belongs to it.
  write_png(paths[0], QColor(10, 10, 10), QSize(610, 305));
  {
    RecentThumbnailCache cache;
    CHECK(settled_state(cache, paths[0]) == RecentThumbnailState::ready);
    CHECK(near_color(center_color(*cache.image(paths[0])), QColor(10, 10, 10)));

    // The picture of an open document replaces what the file's own decode gave.
    QImage composite(900, 450, QImage::Format_RGBA8888);
    composite.fill(QColor(250, 120, 0));
    cache.store(paths[1], patchy::ui::recent_thumbnail_source(composite));
    CHECK(process_events_until([&] { return cache.state(paths[1]) == RecentThumbnailState::ready; }, 8000));
    CHECK(near_color(center_color(*cache.image(paths[1])), QColor(250, 120, 0)));
    QImage stored;
    CHECK(stored.load(patchy::ui::recent_thumbnail_cache_file(paths[1]), "PNG"));
    CHECK(near_color(center_color(stored), QColor(250, 120, 0)));
    CHECK(stored.width() == patchy::ui::kRecentThumbnailStoredSide);

    // Removing an entry deletes its file and nothing else.
    cache.forget({paths[1]});
    CHECK(wait_until_idle(cache));
    CHECK(!QFileInfo::exists(patchy::ui::recent_thumbnail_cache_file(paths[1])));
    CHECK(cache.state(paths[1]) == RecentThumbnailState::unknown);
    CHECK(QFileInfo::exists(patchy::ui::recent_thumbnail_cache_file(paths[2])));
    CHECK(QFileInfo::exists(paths[1]));  // the user's file itself is never touched

    // The sweep keeps the listed entries and leaves files that are not the cache's alone.
    const auto foreign = cache_dir + QStringLiteral("/holiday.png");
    write_png(foreign, QColor(1, 2, 3));
    cache.retain_only({paths[2], psd});
    CHECK(wait_until_idle(cache));
    CHECK(QFileInfo::exists(patchy::ui::recent_thumbnail_cache_file(paths[2])));
    CHECK(QFileInfo::exists(patchy::ui::recent_thumbnail_cache_file(psd)));
    CHECK(!QFileInfo::exists(patchy::ui::recent_thumbnail_cache_file(paths[0])));
    CHECK(!QFileInfo::exists(patchy::ui::recent_thumbnail_cache_file(paths[3])));
    CHECK(QFileInfo::exists(foreign));
    CHECK(QDir(cache_dir).entryList(QDir::Files).size() == 3);
  }
}

void ui_recent_thumbnails_skip_network_missing_and_unreadable_files() {
  using namespace patchy::test::ui;
  const auto cache_dir = scratch_file(QStringLiteral("skip-cache"));
  if (QFileInfo::exists(cache_dir)) {
    CHECK(remove_test_scratch_dir(cache_dir));
  }
  EnvironmentGuard cache_guard("PATCHY_RECENT_THUMBNAILS_DIR", cache_dir);

  // Network forms are told apart from their text alone, before anything could stat them. The
  // host is under the reserved .invalid domain, so even a mistake could reach no machine.
  const QStringList network_paths{
      QStringLiteral("\\\\patchy-test-host.invalid\\share\\file.psd"),
      QStringLiteral("//patchy-test-host.invalid/share/photo.png"),
      QStringLiteral("\\\\?\\UNC\\patchy-test-host.invalid\\share\\file.psd"),
      QStringLiteral("\\\\.\\pipe\\patchy-test"),
  };
  for (const auto& path : network_paths) {
    CHECK(patchy::ui::path_is_on_network_location(path, {}));
  }

  const auto missing = scratch_file(QStringLiteral("never-written.png"));
  QFile::remove(missing);
  const auto garbage = scratch_file(QStringLiteral("garbage.png"));
  {
    QFile file(garbage);
    CHECK(file.open(QIODevice::WriteOnly));
    file.write(QByteArray(4096, 'x'));
  }
  // An XCF header with nothing after it: Patchy's reader refuses it.
  const auto unsupported = scratch_file(QStringLiteral("layers.xcf"));
  {
    QFile file(unsupported);
    CHECK(file.open(QIODevice::WriteOnly));
    file.write("gimp xcf v011\0", 14);
    file.write(QByteArray(512, '\0'));
  }
  // A PNG whose header claims more pixels than the cap: never decoded.
  const auto huge = scratch_file(QStringLiteral("huge-header.png"));
  {
    QImage small(8, 8, QImage::Format_RGB32);
    small.fill(Qt::red);
    QByteArray bytes;
    QBuffer buffer(&bytes);
    CHECK(buffer.open(QIODevice::WriteOnly));
    CHECK(small.save(&buffer, "PNG"));
    // IHDR's width and height follow the 8-byte signature, the chunk length and "IHDR"; the
    // chunk's CRC covers "IHDR" and its 13 data bytes, so the header stays a valid one.
    const QByteArray big = QByteArray::fromHex("0000753000007530");  // 30000 x 30000
    bytes.replace(16, 8, big);
    quint32 crc = 0xFFFFFFFFU;
    for (const char byte : bytes.mid(12, 17)) {
      crc ^= static_cast<unsigned char>(byte);
      for (int bit = 0; bit < 8; ++bit) {
        crc = (crc >> 1) ^ (0xEDB88320U & (0U - (crc & 1U)));
      }
    }
    QByteArray crc_bytes;
    put_u32(crc_bytes, ~crc);
    bytes.replace(29, 4, crc_bytes);
    QFile file(huge);
    CHECK(file.open(QIODevice::WriteOnly));
    file.write(bytes);
  }
  const auto folder = scratch_file(QStringLiteral("a-folder.png"));
  CHECK(QDir().mkpath(folder));

  // Network names of the kinds the slower readers open: refused just the same.
  QStringList not_local = network_paths;
  not_local << QStringLiteral("\\\\patchy-test-host.invalid\\share\\layers.xcf")
            << QStringLiteral("//patchy-test-host.invalid/share/pages.pdf")
            << QStringLiteral("\\\\patchy-test-host.invalid\\share\\drawing.svg")
            << QStringLiteral("\\\\patchy-test-host.invalid\\share\\photo.nef")
            << QStringLiteral("\\\\patchy-test-host.invalid\\share\\painting.kra");
  // A path's network form survives the cache's own spelling of it where "//host/share" is a
  // network name (Windows); elsewhere a network location is a mount, which a test cannot make.
  const bool unc_is_network = unc_paths_stay_network();
  // With the network reads off (Preferences), which is all this test is about: its host does
  // not exist, and nothing may even ask for it.
  RecentThumbnailCache cache;
  cache.set_network_reads_enabled(false);
  {
    const int opens = patchy::ui::recent_thumbnail_file_opens_for_testing();
    const int reads = patchy::ui::recent_thumbnail_document_reads_for_testing();
    QStringList untouched = not_local;
    untouched << missing << folder;
    for (const auto& path : untouched) {
      CHECK(settled_state(cache, path) == RecentThumbnailState::unavailable);
      CHECK(cache.image(path) == nullptr);
      CHECK(!cache.reason_text(path).isEmpty());  // the cell's tooltip says why
    }
    CHECK(wait_until_idle(cache));
    if (unc_is_network) {
      for (const auto& path : not_local) {
        CHECK(cache.reason(path) == RecentThumbnailReason::network);
      }
    }
    CHECK(cache.reason(missing) == RecentThumbnailReason::missing);
    CHECK(cache.reason(folder) == RecentThumbnailReason::missing);
    // No reader was reached, and nothing was written: the folder was not even created.
    CHECK(patchy::ui::recent_thumbnail_file_opens_for_testing() == opens);
    CHECK(patchy::ui::recent_thumbnail_document_reads_for_testing() == reads);
    CHECK(!QFileInfo::exists(cache_dir) || QDir(cache_dir).entryList(QDir::Files).isEmpty());
  }
  // Files that are there and have no picture: each gets a "no picture" marker (so it is not
  // read again at every start) and never a picture.
  const QStringList no_picture{garbage, unsupported, huge};
  for (const auto& path : no_picture) {
    CHECK(settled_state(cache, path) == RecentThumbnailState::unavailable);
    CHECK(cache.image(path) == nullptr);
    CHECK(cache.reason(path) == RecentThumbnailReason::no_picture);
  }
  CHECK(wait_until_idle(cache));
  CHECK(QDir(cache_dir).entryList({QStringLiteral("*.png")}, QDir::Files).isEmpty());
  CHECK(QDir(cache_dir).entryList({QStringLiteral("*.none")}, QDir::Files).size() == no_picture.size());
  cache.retain_only({});
  CHECK(wait_until_idle(cache));
  // The picture of a document Patchy has open is the one picture a network file gets: stored
  // from memory, with no look at the file (its host does not exist), and shown as stored from
  // then on.
  if (unc_is_network) {
    const int opens = patchy::ui::recent_thumbnail_file_opens_for_testing();
    const int reads = patchy::ui::recent_thumbnail_document_reads_for_testing();
    const QColor color(40, 110, 200);
    QImage composite(1280, 640, QImage::Format_RGBA8888);
    composite.fill(color);
    cache.store(network_paths[0], composite, patchy::ui::FileStamp{226239, 1428748695000});
    CHECK(process_events_until([&] { return cache.state(network_paths[0]) == RecentThumbnailState::ready; }, 8000));
    CHECK(wait_until_idle(cache));
    CHECK(cache.reason(network_paths[0]) == RecentThumbnailReason::none);
    CHECK(cache.reason_text(network_paths[0]).isEmpty());
    CHECK(cache.image(network_paths[0]) != nullptr);
    CHECK(near_color(center_color(*cache.image(network_paths[0])), color));
    const auto stored_name = QFileInfo(patchy::ui::recent_thumbnail_cache_file(network_paths[0])).fileName();
    CHECK(QDir(cache_dir).entryList(QDir::Files) == QStringList{stored_name});
    QImage stored;
    CHECK(stored.load(patchy::ui::recent_thumbnail_cache_file(network_paths[0]), "PNG"));
    CHECK(stored.size() == QSize(patchy::ui::kRecentThumbnailStoredSide, patchy::ui::kRecentThumbnailStoredSide / 2));
    {
      // The next start of Patchy: the stored picture, and still none for a file never opened.
      RecentThumbnailCache next_start;
      next_start.set_network_reads_enabled(false);
      CHECK(settled_state(next_start, network_paths[0]) == RecentThumbnailState::ready);
      CHECK(near_color(center_color(*next_start.image(network_paths[0])), color));
      CHECK(settled_state(next_start, network_paths[1]) == RecentThumbnailState::unavailable);
      CHECK(next_start.reason(network_paths[1]) == RecentThumbnailReason::network);
      // The Home Screen is shown again: the same picture, with no look at the file.
      next_start.refresh_all();
      CHECK(settled_state(next_start, network_paths[0]) == RecentThumbnailState::ready);
      CHECK(wait_until_idle(next_start));
    }
    CHECK(patchy::ui::recent_thumbnail_file_opens_for_testing() == opens);
    CHECK(patchy::ui::recent_thumbnail_document_reads_for_testing() == reads);
    // A removed entry's picture is deleted like any other.
    cache.forget({network_paths[0]});
    CHECK(wait_until_idle(cache));
  }
  CHECK(QDir(cache_dir).entryList(QDir::Files).isEmpty());
  // An empty path (the no-match placeholder row) is never a request.
  cache.request(QString());
  CHECK(cache.state(QString()) == RecentThumbnailState::unknown);
  CHECK(!cache.busy());
}

// --- The grid view on the Home Screen ---------------------------------------------------------

void ui_start_panel_recent_grid_view_toggles_and_persists() {
  using namespace patchy::test::ui;
  GridTestSettings settings;
  settings.set_grid(false);
  QStringList recent;
  recent << write_png(scratch_file(QStringLiteral("toggle-red.png")), QColor(200, 50, 50))
         << write_png(scratch_file(QStringLiteral("toggle-green.png")), QColor(50, 170, 70))
         << write_png(scratch_file(QStringLiteral("toggle-blue.png")), QColor(60, 90, 210));
  settings.set_recent(recent);

  {
    MainWindow window;
    show_window_empty(window);
    window.resize(1280, 860);
    QApplication::processEvents();
    auto parts = panel_parts(window);
    CHECK(process_events_until([&] { return parts.list->count() == 3; }));

    // With the list chosen no thumbnail is made or stored.
    CHECK(parts.list_button->isVisible() && parts.grid_button->isVisible());
    CHECK(parts.list_button->isCheckable() && parts.grid_button->isCheckable());
    CHECK(parts.list_button->text() == QStringLiteral("List"));
    CHECK(parts.grid_button->text() == QStringLiteral("Grid"));
    CHECK(parts.list_button->isChecked() && !parts.grid_button->isChecked());
    CHECK(!parts.panel->recent_grid_view());
    CHECK(!parts.list->grid_view() && !parts.list->shows_cells());
    const int list_row_height = parts.list->visualItemRect(parts.list->item(0)).height();
    CHECK(list_row_height == patchy::ui::recent_row_height());
    parts.list->viewport()->repaint();
    CHECK(parts.panel->recent_thumbnails().state(recent[0]) == RecentThumbnailState::unknown);
    CHECK(!parts.panel->recent_thumbnails().busy());
    CHECK(!QFileInfo::exists(patchy::ui::recent_thumbnail_cache_file(recent[0])));

    // Grid: the same three entries as cells, side by side, each with its picture.
    click(*parts.grid_button, parts.grid_button->rect().center());
    CHECK(parts.panel->recent_grid_view());
    CHECK(parts.grid_button->isChecked() && !parts.list_button->isChecked());
    CHECK(patchy::ui::stored_start_panel_recent_grid_view());
    CHECK(parts.list->grid_view() && parts.list->shows_cells());
    CHECK(parts.list->count() == 3);
    QApplication::processEvents();
    const auto first = parts.list->visualItemRect(parts.list->item(0));
    const auto second = parts.list->visualItemRect(parts.list->item(1));
    CHECK(first.size() == parts.list->grid_cell_size());
    CHECK(first.height() == RecentFileList::grid_cell_height(first.width()));
    CHECK(second.top() == first.top());
    CHECK(second.left() >= first.right());
    CHECK(first.width() >= patchy::ui::kRecentGridMinCellWidth);
    // The picture box is 4:3 and grows with the cell.
    const auto picture_box = RecentFileList::grid_picture_rect(first);
    CHECK(picture_box.height() == picture_box.width() * 3 / 4);
    for (int row = 0; row < 3; ++row) {
      CHECK(parts.list->item(row)->data(kRecentPathRole).toString() == recent[row]);
      CHECK(parts.list->item(row)->toolTip() == QDir::toNativeSeparators(recent[row]));
    }
    CHECK(all_thumbnails_settled(parts));
    for (const auto& path : recent) {
      CHECK(parts.panel->recent_thumbnails().state(path) == RecentThumbnailState::ready);
      CHECK(QFileInfo::exists(patchy::ui::recent_thumbnail_cache_file(path)));
    }
    // The cached picture is what the cell shows: the middle of each picture box has its color.
    parts.list->viewport()->repaint();
    const QImage shot = parts.list->viewport()->grab().toImage();
    const std::vector<QColor> colors{QColor(200, 50, 50), QColor(50, 170, 70), QColor(60, 90, 210)};
    for (int row = 0; row < 3; ++row) {
      const auto picture = RecentFileList::grid_picture_rect(parts.list->visualItemRect(parts.list->item(row)));
      CHECK(near_color(shot.pixelColor(picture.center()), colors[static_cast<std::size_t>(row)]));
    }
    save_widget_artifact("ui_start_panel_recent_grid", window);
  }

  // The choice survives a restart: a new window starts in the grid.
  {
    MainWindow window;
    show_window_empty(window);
    auto parts = panel_parts(window);
    CHECK(process_events_until([&] { return parts.list->count() == 3; }));
    CHECK(parts.panel->recent_grid_view());
    CHECK(parts.grid_button->isChecked());
    CHECK(parts.list->shows_cells());

    // Back to the list: stored as an explicit value (a missing key means the default, which
    // is the grid) and rows again. The cached pictures stay while Patchy runs
    // (ui_start_panel_recent_list_deletes_the_pictures_at_quit has their end).
    for (const auto& path : recent) {
      CHECK(QFileInfo::exists(patchy::ui::recent_thumbnail_cache_file(path)));
    }
    click(*parts.list_button, parts.list_button->rect().center());
    CHECK(!parts.panel->recent_grid_view());
    CHECK(!patchy::ui::stored_start_panel_recent_grid_view());
    CHECK(patchy::ui::app_settings().contains(QStringLiteral("startPanel/recentFilesGridView")));
    CHECK(!patchy::ui::app_settings().value(QStringLiteral("startPanel/recentFilesGridView")).toBool());
    process_events_for(100);
    CHECK(wait_until_idle(parts.panel->recent_thumbnails()));
    for (const auto& path : recent) {
      CHECK(QFileInfo::exists(patchy::ui::recent_thumbnail_cache_file(path)));
      CHECK(QFileInfo::exists(path));
    }
    CHECK(!parts.list->shows_cells());
    QApplication::processEvents();
    CHECK(parts.list->visualItemRect(parts.list->item(0)).height() == patchy::ui::recent_row_height());
    CHECK(parts.list->visualItemRect(parts.list->item(1)).top() > parts.list->visualItemRect(parts.list->item(0)).top());
    // A click on the button that is already checked changes nothing.
    click(*parts.list_button, parts.list_button->rect().center());
    CHECK(parts.list_button->isChecked() && !parts.grid_button->isChecked());
  }
  {
    MainWindow window;
    show_window_empty(window);
    auto parts = panel_parts(window);
    CHECK(!parts.panel->recent_grid_view());
    CHECK(parts.list_button->isChecked());
  }
}

void ui_start_panel_recent_grid_filter_menu_and_remove() {
  using namespace patchy::test::ui;
  GridTestSettings settings;
  settings.set_grid(true);
  QStringList recent;
  recent << write_png(scratch_file(QStringLiteral("grid-alpha.png")), QColor(200, 50, 50))
         << write_png(scratch_file(QStringLiteral("grid-beta.png")), QColor(50, 170, 70))
         << write_png(scratch_file(QStringLiteral("grid-gamma.png")), QColor(60, 90, 210))
         << write_png(scratch_file(QStringLiteral("grid-delta.png")), QColor(210, 180, 40));
  // One entry with no picture: a file that is not an image at all.
  const auto broken = scratch_file(QStringLiteral("grid-broken.png"));
  {
    QFile file(broken);
    CHECK(file.open(QIODevice::WriteOnly));
    file.write(QByteArray(2048, 'z'));
  }
  recent << broken;
  settings.set_recent(recent);
  const auto stored_recent_files = [] {
    auto store = patchy::ui::app_settings();
    store.sync();
    return store.value(QStringLiteral("recentFiles")).toStringList();
  };

  MainWindow window;
  show_window_empty(window);
  window.resize(1280, 860);
  QApplication::processEvents();
  auto parts = panel_parts(window);
  CHECK(process_events_until([&] { return parts.list->count() == 5; }));
  CHECK(parts.list->shows_cells());
  CHECK(all_thumbnails_settled(parts));
  auto& thumbnails = parts.panel->recent_thumbnails();
  for (int index = 0; index < 4; ++index) {
    CHECK(thumbnails.state(recent[index]) == RecentThumbnailState::ready);
    CHECK(QFileInfo::exists(patchy::ui::recent_thumbnail_cache_file(recent[index])));
  }
  // The file with no picture is a placeholder cell, quietly: no dialog, no cache file.
  CHECK(thumbnails.state(broken) == RecentThumbnailState::unavailable);
  CHECK(!QFileInfo::exists(patchy::ui::recent_thumbnail_cache_file(broken)));
  CHECK(QApplication::activeModalWidget() == nullptr);
  save_widget_artifact("ui_start_panel_recent_grid_placeholder", window);

  // The name filter narrows the cells the way it narrows the rows.
  process_events_for(100);  // the layout at rest first (it settles over a few passes)
  const QRect unfiltered_box = parts.list->geometry();
  const QPoint unfiltered_filter_place = parts.filter->mapTo(parts.panel, QPoint(0, 0));
  parts.filter->setText(QStringLiteral("grid-beta"));
  QApplication::processEvents();
  CHECK(parts.list->count() == 1);
  CHECK(parts.list->shows_cells());
  CHECK(parts.list->item(0)->data(kRecentPathRole).toString() == recent[1]);
  // Typing a filter never resizes the box or moves anything: it keeps the size the whole
  // list gave it, with the matches at its top.
  process_events_for(50);
  CHECK(parts.list->geometry() == unfiltered_box);
  CHECK(parts.filter->mapTo(parts.panel, QPoint(0, 0)) == unfiltered_filter_place);
  save_widget_artifact("ui_start_panel_recent_grid_filtered", window);

  // No match: the placeholder row, full width, as in list view.
  parts.filter->setText(QStringLiteral("zzz-no-such-file"));
  QApplication::processEvents();
  CHECK(parts.list->count() == 1);
  CHECK(parts.list->item(0)->data(kRecentPathRole).toString().isEmpty());
  CHECK(parts.list->item(0)->text() == QStringLiteral("No matching recent files"));
  CHECK(parts.list->grid_view() && !parts.list->shows_cells());
  CHECK(parts.list->visualItemRect(parts.list->item(0)).width() > parts.list->viewport()->width() / 2);
  process_events_for(50);
  CHECK(parts.list->geometry() == unfiltered_box);
  click(*parts.list->viewport(), parts.list->visualItemRect(parts.list->item(0)).center());
  CHECK(parts.tabs->count() == 0);
  parts.filter->clear();
  QApplication::processEvents();
  CHECK(parts.list->count() == 5);
  CHECK(parts.list->shows_cells());

  // The remove (x) button sits on the hovered cell's picture and removes that entry only,
  // taking its cached thumbnail with it.
  const auto button_center = [&parts](int row) {
    return RecentFileList::grid_remove_button_rect(parts.list->visualItemRect(parts.list->item(row))).center();
  };
  CHECK(parts.list->has_remove_button());
  send_mouse(*parts.list->viewport(), QEvent::MouseMove, button_center(2), Qt::NoButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(parts.list->remove_button_hovered(2));
  CHECK(RecentFileList::grid_picture_rect(parts.list->visualItemRect(parts.list->item(2))).contains(button_center(2)));
  save_widget_artifact("ui_start_panel_recent_grid_remove_hover", window);
  click(*parts.list->viewport(), button_center(2));
  QApplication::processEvents();
  CHECK(parts.tabs->count() == 0);
  CHECK(process_events_until([&] { return parts.list->count() == 4; }));
  CHECK(!stored_recent_files().contains(recent[2]));
  CHECK(process_events_until([&] { return !QFileInfo::exists(patchy::ui::recent_thumbnail_cache_file(recent[2])); }, 8000));
  CHECK(QFileInfo::exists(patchy::ui::recent_thumbnail_cache_file(recent[0])));
  CHECK(QFileInfo::exists(recent[2]));  // only the entry and its thumbnail go, never the file

  // The context menu on a cell is the list's: Remove from Recent Files does the same.
  bool saw_remove = false;
  QTimer::singleShot(0, guarded([&] {
    for (auto* widget : QApplication::topLevelWidgets()) {
      auto* menu = qobject_cast<QMenu*>(widget);
      if (menu == nullptr || menu->objectName() != QStringLiteral("recentFileContextMenu")) {
        continue;
      }
      auto* remove_action = find_menu_action_by_text(*menu, QStringLiteral("Remove from Recent Files"));
      CHECK(remove_action != nullptr);
      if (remove_action != nullptr) {
        remove_action->trigger();
        saw_remove = true;
      }
      menu->close();
      return;
    }
  }));
  const auto context_point = parts.list->visualItemRect(parts.list->item(0)).center();
  QContextMenuEvent context_event(QContextMenuEvent::Mouse, context_point,
                                  parts.list->viewport()->mapToGlobal(context_point));
  QApplication::sendEvent(parts.list->viewport(), &context_event);
  QApplication::processEvents();
  QApplication::processEvents();
  CHECK(saw_remove);
  CHECK(process_events_until([&] { return parts.list->count() == 3; }));
  CHECK(!stored_recent_files().contains(recent[0]));
  CHECK(process_events_until([&] { return !QFileInfo::exists(patchy::ui::recent_thumbnail_cache_file(recent[0])); }, 8000));
  CHECK(QFileInfo::exists(patchy::ui::recent_thumbnail_cache_file(recent[1])));

  // File > Open Recent File > Clear Recent Files empties the cache folder of them all.
  auto* clear_action = window.findChild<QAction*>(QStringLiteral("fileClearRecentAction"));
  CHECK(clear_action != nullptr);
  clear_action->trigger();
  QApplication::processEvents();
  CHECK(stored_recent_files().isEmpty());
  CHECK(!parts.list->isVisible());
  CHECK(!parts.grid_button->isVisible() && !parts.list_button->isVisible());
  CHECK(process_events_until(
      [&] {
        return !QFileInfo::exists(patchy::ui::recent_thumbnail_cache_file(recent[1])) &&
               !QFileInfo::exists(patchy::ui::recent_thumbnail_cache_file(recent[3]));
      },
      8000));
}

void ui_start_panel_recent_grid_click_and_enter_open_files() {
  using namespace patchy::test::ui;
  GridTestSettings settings;
  settings.set_grid(true);
  QStringList recent;
  recent << write_png(scratch_file(QStringLiteral("open-one.png")), QColor(200, 50, 50), QSize(48, 32))
         << write_png(scratch_file(QStringLiteral("open-two.png")), QColor(50, 170, 70), QSize(40, 30))
         << write_png(scratch_file(QStringLiteral("open-three.png")), QColor(60, 90, 210), QSize(36, 24));
  settings.set_recent(recent);

  MainWindow window;
  show_window_empty(window);
  window.resize(1280, 860);
  QApplication::processEvents();
  auto parts = panel_parts(window);
  CHECK(process_events_until([&] { return parts.list->count() == 3; }));
  CHECK(parts.list->shows_cells());

  // A click on a cell opens its file.
  click(*parts.list->viewport(), parts.list->visualItemRect(parts.list->item(1)).center());
  CHECK(process_events_until([&] { return parts.tabs->count() == 1; }));
  CHECK(MainWindowTestAccess::active_session_path(window) == recent[1]);
  CHECK(!parts.panel->isVisible());
  CHECK(MainWindowTestAccess::close_document_tab(window, 0));
  CHECK(process_events_until([&] { return parts.panel->isVisible(); }));
  // The file just opened is the first cell now, as it is the first row in list view.
  CHECK(parts.list->shows_cells());
  CHECK(parts.list->item(0)->data(kRecentPathRole).toString() == recent[1]);

  // Enter in the filter opens the first match.
  parts.filter->setFocus();
  parts.filter->setText(QStringLiteral("open-three"));
  QApplication::processEvents();
  CHECK(parts.list->count() == 1);
  QTest::keyClick(parts.filter, Qt::Key_Return);
  CHECK(process_events_until([&] { return parts.tabs->count() == 1; }));
  CHECK(MainWindowTestAccess::active_session_path(window) == recent[2]);
  MainWindowTestAccess::mark_active_session_saved(window);
}

void ui_start_panel_recent_grid_stores_the_opened_documents_picture() {
  using namespace patchy::test::ui;
  GridTestSettings settings;
  settings.set_grid(true);
  settings.set_recent({});
  // An OpenRaster file whose own merged image (green) is not what its layer holds (red). The
  // worker's picture is the file's merged image; once Patchy has opened the file, the picture
  // is the document as Patchy opened it.
  const QColor file_preview(40, 190, 70);
  const QColor layer_color(210, 50, 50);
  const auto path = write_container(
      scratch_file(QStringLiteral("stored-picture.ora")), "image/openraster",
      {{"stack.xml",
        to_vector(QByteArray("<?xml version='1.0' encoding='UTF-8'?><image version=\"0.0.3\" w=\"240\" h=\"120\">"
                             "<stack><layer name=\"Layer\" src=\"data/layer.png\" x=\"0\" y=\"0\"/></stack></image>")),
        true},
       {"data/layer.png", to_vector(png_bytes(layer_color, QSize(240, 120))), true},
       {"mergedimage.png", to_vector(png_bytes(file_preview, QSize(240, 120))), true}});
  QFile::remove(patchy::ui::recent_thumbnail_cache_file(path));

  MainWindow window;
  show_window_empty(window);
  window.resize(1280, 860);
  QApplication::processEvents();
  auto parts = panel_parts(window);
  const auto cache_file = patchy::ui::recent_thumbnail_cache_file(path);
  {
    // Before Patchy has opened it, the picture is the one the file carries.
    RecentThumbnailCache probe;
    CHECK(settled_state(probe, path) == RecentThumbnailState::ready);
    CHECK(near_color(center_color(*probe.image(path)), file_preview));
    CHECK(wait_until_idle(probe));
  }

  const auto time_before_open = QFileInfo(cache_file).lastModified();
  MainWindowTestAccess::open_document_path(window, path);
  CHECK(parts.tabs->count() == 1);
  // The first render lands a moment after the open; the window stores the picture then. The
  // wait looks at the file's time and never opens it: Windows refuses to replace a file that
  // is open, the worker tries once, and a wait that kept reading the file could meet it.
  CHECK(process_events_until(
      [&] {
        return QFileInfo(cache_file).lastModified() != time_before_open && !parts.panel->recent_thumbnails().busy();
      },
      10000));
  QImage stored;
  CHECK(stored.load(cache_file, "PNG"));
  CHECK(near_color(center_color(stored), layer_color));
  CHECK(stored.width() <= patchy::ui::kRecentThumbnailStoredSide);
  CHECK(stored.height() <= patchy::ui::kRecentThumbnailStoredSide);
  CHECK(std::max(stored.width(), stored.height()) > 16);

  CHECK(MainWindowTestAccess::close_document_tab(window, 0));
  CHECK(process_events_until([&] { return parts.panel->isVisible() && parts.list->count() == 1; }));
  CHECK(parts.list->shows_cells());
  CHECK(all_thumbnails_settled(parts));
  CHECK(parts.panel->recent_thumbnails().state(path) == RecentThumbnailState::ready);
  save_widget_artifact("ui_start_panel_recent_grid_stored_picture", window);
}

// A file on a network location is never read for its picture, so its cell shows the picture
// Patchy stored when the file was opened or saved, or none; and a cell without a picture says
// why on a second line of its tooltip.
void ui_start_panel_recent_grid_network_files_and_no_picture_reasons() {
  using namespace patchy::test::ui;
  GridTestSettings settings;
  settings.set_grid(true);
  // Preferences > Application keeps the network reads off here: the window then contacts no
  // server (the test's host does not exist), and a network file's picture is the stored one.
  SettingsValueRestorer network_restorer(QStringLiteral("startPanel/networkThumbnails"));
  patchy::ui::set_stored_start_panel_network_thumbnails(false);
  patchy::ui::app_settings().sync();
  EnvironmentGuard cache_guard("PATCHY_RECENT_THUMBNAILS_DIR", fresh_cache_dir(QStringLiteral("network-grid-cache")));
  const bool unc_is_network = unc_paths_stay_network();
  // The reported share layout: a folder and a file with a trade mark sign in their names.
  const auto opened = q(u8"//patchy-test-host.invalid/Vault/Screenshots/Bloodborne\u2122/Bloodborne\u2122_20150411193815.jpg");
  const auto never_opened = QStringLiteral("//patchy-test-host.invalid/Vault/Screenshots/never-opened.jpg");
  const auto local = write_png(scratch_file(QStringLiteral("network-grid-local.png")), QColor(50, 170, 70));
  const auto broken = write_bytes(scratch_file(QStringLiteral("network-grid-broken.png")), QByteArray(2048, 'z'));
  QStringList recent;
  if (unc_is_network) {
    recent << opened << never_opened;
  }
  recent << local << broken;
  settings.set_recent(recent);

  MainWindow window;
  show_window_empty(window);
  window.resize(1280, 860);
  QApplication::processEvents();
  auto parts = panel_parts(window);
  CHECK(!parts.panel->recent_thumbnails().network_reads_enabled());  // the stored choice, read when built
  CHECK(process_events_until([&] { return parts.list->count() == recent.size(); }));
  CHECK(parts.list->shows_cells());
  CHECK(all_thumbnails_settled(parts));
  auto& thumbnails = parts.panel->recent_thumbnails();
  const auto shown_path = [](const QString& path) { return QDir::toNativeSeparators(path); };
  const auto with_reason = [&](const QString& path) {
    return shown_path(path) + QLatin1Char('\n') + thumbnails.reason_text(path);
  };

  // A cell with a picture keeps the plain path; one without says why under it.
  CHECK(thumbnails.state(local) == RecentThumbnailState::ready);
  CHECK(cell_tooltip(parts, local) == shown_path(local));
  CHECK(thumbnails.reason(broken) == RecentThumbnailReason::no_picture);
  CHECK(!thumbnails.reason_text(broken).isEmpty());
  CHECK(cell_tooltip(parts, broken) == with_reason(broken));

  if (unc_is_network) {
    for (const auto& path : {opened, never_opened}) {
      CHECK(thumbnails.state(path) == RecentThumbnailState::unavailable);
      CHECK(thumbnails.reason(path) == RecentThumbnailReason::network);
      CHECK(thumbnails.reason_text(path).contains(QStringLiteral("network location")));
      CHECK(cell_tooltip(parts, path) == with_reason(path));
    }
    // The tooltip itself, as it is drawn: the path, and the reason under it.
    for (auto* top : QApplication::topLevelWidgets()) {
      if (top->inherits("QTipLabel") && top->isVisible()) {
        save_widget_artifact("ui_start_panel_recent_grid_network_tooltip", *top);
      }
    }
    QToolTip::hideText();
    save_widget_artifact("ui_start_panel_recent_grid_network_no_picture", window);

    // What the window does when a file is opened or saved with the grid on: the canvas picture
    // is stored. On a network location it is kept as it is, and nothing looks at the file.
    const int opens = patchy::ui::recent_thumbnail_file_opens_for_testing();
    const QColor color(40, 110, 200);
    QImage canvas(960, 540, QImage::Format_RGB32);
    canvas.fill(color);
    thumbnails.store(opened, canvas, patchy::ui::FileStamp{226239, 1428748695000});
    CHECK(process_events_until([&] { return thumbnails.state(opened) == RecentThumbnailState::ready; }, 8000));
    CHECK(all_thumbnails_settled(parts));
    CHECK(thumbnails.image(opened) != nullptr);
    CHECK(near_color(center_color(*thumbnails.image(opened)), color));
    CHECK(cell_tooltip(parts, opened) == shown_path(opened));
    CHECK(cell_tooltip(parts, never_opened) == with_reason(never_opened));
    // The panel is shown again (a document was closed): every cell gets another look, and the
    // network file's is at its stored picture only.
    thumbnails.refresh_all();
    CHECK(all_thumbnails_settled(parts));
    CHECK(thumbnails.state(opened) == RecentThumbnailState::ready);
    CHECK(thumbnails.state(never_opened) == RecentThumbnailState::unavailable);
    // No file was opened for any of it: the local picture comes from its cache file and the
    // broken file's marker answers.
    CHECK(patchy::ui::recent_thumbnail_file_opens_for_testing() == opens);
  }
  QToolTip::hideText();
  save_widget_artifact("ui_start_panel_recent_grid_network_stored_picture", window);
}

// --- The section uses the window's space (GitHub issue 750 follow-up) ---------------------------

// What the Recent Files section looks like right now, for comparing two window sizes.
struct SectionShape {
  QRect section;       // in panel coordinates
  QRect box;           // the list box, in panel coordinates
  QRect block;         // the compact header-and-buttons block, in panel coordinates
  int columns{0};      // cells in the first row (1 in list view)
  int rows_in_view{0}; // rows (of cells) wholly inside the box
  // Where the room for the section ends: the panel's bottom margin, or the top of the update
  // status line while that shows.
  int floor{0};
  int panel_width{0};
};

SectionShape section_shape(MainWindow& window, PanelParts& parts) {
  QApplication::processEvents();
  QApplication::processEvents();
  auto* section = window.findChild<QWidget*>(QStringLiteral("startPanelRecentSection"));
  auto* column = window.findChild<QWidget*>(QStringLiteral("startPanelColumn"));
  auto* status = window.findChild<QLabel*>(QStringLiteral("startPanelUpdateStatus"));
  CHECK(section != nullptr && column != nullptr && status != nullptr && parts.panel->layout() != nullptr);
  SectionShape shape;
  shape.section = QRect(section->mapTo(parts.panel, QPoint(0, 0)), section->size());
  shape.box = QRect(parts.list->mapTo(parts.panel, QPoint(0, 0)), parts.list->size());
  shape.block = QRect(column->mapTo(parts.panel, QPoint(0, 0)), column->size());
  shape.floor = status->isVisible() ? status->mapTo(parts.panel, QPoint(0, 0)).y()
                                    : parts.panel->height() - parts.panel->layout()->contentsMargins().bottom();
  shape.panel_width = parts.panel->width();
  const int top = parts.list->visualItemRect(parts.list->item(0)).top();
  const QRect view = parts.list->viewport()->rect();
  int last_whole_bottom = -1;
  for (int row = 0; row < parts.list->count(); ++row) {
    const auto rect = parts.list->visualItemRect(parts.list->item(row));
    if (rect.top() == top) {
      ++shape.columns;
    }
    if (view.contains(rect) && rect.bottom() > last_whole_bottom) {
      last_whole_bottom = rect.bottom();
      ++shape.rows_in_view;
    }
  }
  return shape;
}

bool operator==(const SectionShape& a, const SectionShape& b) {
  return a.section == b.section && a.box == b.box && a.block == b.block && a.columns == b.columns &&
         a.rows_in_view == b.rows_in_view && a.floor == b.floor && a.panel_width == b.panel_width;
}

// The shape once the layout has come to rest: the block, the section and the panel around
// them each lay out on their own pass of the event loop, and the list lays its cells out on
// a timer after a resize.
SectionShape settled_shape(MainWindow& window, PanelParts& parts) {
  auto shape = section_shape(window, parts);
  for (int attempt = 0; attempt < 40; ++attempt) {
    patchy::test::ui::process_events_for(40);
    const auto next = section_shape(window, parts);
    if (next == shape) {
      break;
    }
    shape = next;
  }
  return shape;
}

// clipped_labels, with what it found printed so a failure names the label.
bool no_clipped_labels(QWidget& panel) {
  const auto clipped = patchy::test::ui::clipped_labels(panel);
  for (const auto& label : clipped) {
    std::cout << "[i750] clipped label: " << label.toStdString() << "\n";
  }
  return clipped.isEmpty();
}

QStringList seed_recent_pictures(GridTestSettings& settings, const QString& stem, int count) {
  QStringList recent;
  for (int index = 0; index < count; ++index) {
    recent << write_png(scratch_file(QStringLiteral("%1-%2.png").arg(stem).arg(index, 2, 10, QLatin1Char('0'))),
                        QColor::fromHsv((index * 37) % 360, 170, 210), QSize(96, 64));
  }
  settings.set_recent(recent);
  return recent;
}

// The whole section stays inside the panel, above its bottom margin (and the update status
// line while that shows), and the compact block stays one centered block of its own width.
void check_section_fits(const SectionShape& shape) {
  CHECK(shape.section.left() >= 0 && shape.section.right() < shape.panel_width);
  CHECK(shape.box.left() >= shape.section.left() && shape.box.right() <= shape.section.right());
  CHECK(shape.box.bottom() < shape.floor);
  CHECK(shape.block.left() >= 0 && shape.block.right() < shape.panel_width);
  CHECK(shape.block.bottom() < shape.box.top());
  CHECK(std::abs(shape.block.center().x() - shape.panel_width / 2) <= 2);
  CHECK(std::abs(shape.section.center().x() - shape.panel_width / 2) <= 2);
}

void ui_start_panel_recent_section_grows_with_a_large_window() {
  using namespace patchy::test::ui;
  GridTestSettings settings;
  settings.set_grid(true);
  // Enough that the grid outgrows a 3126 x 1283 window, buttons beside the header and all.
  const auto recent = seed_recent_pictures(settings, QStringLiteral("large"), 60);

  MainWindow window;
  show_window_empty(window);
  window.resize(1280, 860);
  auto parts = panel_parts(window);
  CHECK(process_events_until([&] { return parts.list->count() == 60; }));
  CHECK(parts.list->shows_cells());
  const auto grid_small = settled_shape(window, parts);
  check_section_fits(grid_small);
  CHECK(grid_small.columns >= 3);
  CHECK(grid_small.rows_in_view >= 1);
  CHECK(parts.list->verticalScrollBar()->maximum() > 0);
  save_widget_artifact("ui_start_panel_section_grid_1280", window);

  // About the window of the report: the panel is some 2700 x 1150 px.
  window.resize(3126, 1283);
  const auto grid_large = settled_shape(window, parts);
  check_section_fits(grid_large);
  std::cout << "[i750] grid, 1280 x 860: section " << grid_small.section.width() << " px, " << grid_small.columns
            << " columns, " << grid_small.rows_in_view << " whole rows; 3126 x 1283: section "
            << grid_large.section.width() << " px, " << grid_large.columns << " columns, " << grid_large.rows_in_view
            << " whole rows, cell " << parts.list->grid_cell_size().width() << " x "
            << parts.list->grid_cell_size().height() << " px, block " << grid_large.block.width() << " px at y "
            << grid_large.block.top() << "\n";
  // More columns and more rows than the ordinary window, in a section far wider than the
  // header block, which itself has not stretched.
  CHECK(grid_large.columns > grid_small.columns);
  CHECK(grid_large.rows_in_view > grid_small.rows_in_view);
  CHECK(grid_large.section.width() > 2 * grid_large.block.width());
  CHECK(grid_large.box.width() > grid_small.box.width());
  CHECK(grid_large.section.width() <= 1900);
  CHECK(grid_large.block.width() == grid_small.block.width());
  CHECK(parts.list->grid_cell_size().width() >= patchy::ui::kRecentGridMinCellWidth);
  CHECK(parts.list->grid_cell_size().width() <= 260);
  // The list is long enough to fill the height: the block sits at the top margin and the box
  // reaches down to the panel's bottom margin, with nothing under it (the version is in the
  // header now, and the hidden update status takes no height).
  CHECK(grid_large.block.top() <= 40);
  CHECK(grid_large.floor - grid_large.box.bottom() <= 2);
  CHECK(grid_large.floor == parts.panel->height() - 24);
  CHECK(all_thumbnails_settled(parts));
  save_widget_artifact("ui_start_panel_section_grid_large", window);

  // The update status appears a moment after the window shows. It takes its line from the
  // bottom of the box: the header and the top of the box stay where they are.
  {
    auto* status = window.findChild<QLabel*>(QStringLiteral("startPanelUpdateStatus"));
    CHECK(status != nullptr);
    parts.panel->set_update_status(QStringLiteral("Update available: Patchy 9.99."));
    const auto with_status = settled_shape(window, parts);
    CHECK(status->isVisible());
    check_section_fits(with_status);
    CHECK(with_status.block == grid_large.block);
    CHECK(with_status.box.top() == grid_large.box.top());
    CHECK(with_status.box.bottom() < grid_large.box.bottom());
    CHECK(with_status.floor - with_status.box.bottom() >= 8 && with_status.floor - with_status.box.bottom() <= 16);
    CHECK(status->mapTo(parts.panel, QPoint(0, status->height())).y() <= parts.panel->height() - 24 + 1);
    CHECK(std::abs(status->mapTo(parts.panel, QPoint(status->width() / 2, 0)).x() - parts.panel->width() / 2) <= 2);
    save_widget_artifact("ui_start_panel_section_grid_large_update_status", window);
    parts.panel->set_update_status(QString());
    CHECK(settled_shape(window, parts) == grid_large);
  }

  // List view on the same window: wider and taller than on the ordinary one, but not as wide
  // as the grid (a row that long is hard to read across).
  click(*parts.list_button, parts.list_button->rect().center());
  CHECK(process_events_until([&] { return !parts.list->shows_cells(); }));
  const auto list_large = settled_shape(window, parts);
  CHECK(list_large.box.width() < grid_large.box.width());
  check_section_fits(list_large);
  CHECK(list_large.columns == 1);
  CHECK(list_large.section.width() > list_large.block.width());
  CHECK(list_large.section.width() <= 900);
  CHECK(list_large.rows_in_view > 12);
  CHECK(list_large.block.top() <= 40);
  save_widget_artifact("ui_start_panel_section_list_large", window);

  window.resize(1280, 860);
  const auto list_small = settled_shape(window, parts);
  check_section_fits(list_small);
  std::cout << "[i750] list, 1280 x 860: section " << list_small.section.width() << " px, " << list_small.rows_in_view
            << " whole rows; 3126 x 1283: section " << list_large.section.width() << " px, "
            << list_large.rows_in_view << " whole rows\n";
  save_widget_artifact("ui_start_panel_section_list_1280", window);
  CHECK(list_small.rows_in_view >= 8);  // at least the eight rows the box used to stop at
  CHECK(list_small.rows_in_view < list_large.rows_in_view);
  CHECK(list_small.section.width() <= list_large.section.width());

  // Back to the grid at the ordinary size: exactly the layout this window had before the
  // trip to the large one.
  click(*parts.grid_button, parts.grid_button->rect().center());
  CHECK(process_events_until([&] { return parts.list->shows_cells(); }));
  const auto grid_again = settled_shape(window, parts);
  CHECK(grid_again.box == grid_small.box);
  CHECK(grid_again.section == grid_small.section);
  CHECK(grid_again.block == grid_small.block);
  CHECK(grid_again.columns == grid_small.columns);
  CHECK(grid_again.rows_in_view == grid_small.rows_in_view);
  // And once more through the large size and back, by steps, as a drag of the window edge.
  for (const int width : {1500, 2100, 2700, 3126, 2400, 1700, 1280}) {
    window.resize(width, 860 + (width - 1280) / 5);
    check_section_fits(settled_shape(window, parts));
  }
  window.resize(1280, 860);
  CHECK(settled_shape(window, parts) == grid_small);
}

void ui_start_panel_recent_section_is_only_as_large_as_few_entries_need() {
  using namespace patchy::test::ui;
  GridTestSettings settings;
  settings.set_grid(true);
  const auto recent = seed_recent_pictures(settings, QStringLiteral("few"), 3);

  MainWindow window;
  show_window_empty(window);
  window.resize(3126, 1283);
  auto parts = panel_parts(window);
  CHECK(process_events_until([&] { return parts.list->count() == 3; }));
  const auto grid = settled_shape(window, parts);
  check_section_fits(grid);
  // One row of three cells in a box of their size: no wide empty frame, no empty rows.
  CHECK(grid.columns == 3);
  CHECK(grid.box.height() == parts.list->grid_cell_size().height() + patchy::ui::kRecentListChrome);
  CHECK(grid.box.width() < 900);
  CHECK(grid.box.width() >= grid.block.width());
  CHECK(parts.list->visualItemRect(parts.list->item(2)).right() > parts.list->viewport()->width() * 3 / 4);
  CHECK(parts.list->verticalScrollBar()->maximum() == 0);
  // With this little content the whole block floats about in the middle, as it always did.
  CHECK(grid.block.top() > 150);
  CHECK(grid.floor - grid.box.bottom() > 150);
  save_widget_artifact("ui_start_panel_section_grid_three_entries", window);
  // The update status showing at the bottom moves neither the block nor the box.
  parts.panel->set_update_status(QStringLiteral("Update available: Patchy 9.99."));
  {
    const auto with_status = settled_shape(window, parts);
    CHECK(with_status.block == grid.block);
    CHECK(with_status.box == grid.box);
    CHECK(with_status.floor > with_status.box.bottom() + 150);
  }
  parts.panel->set_update_status(QString());
  CHECK(settled_shape(window, parts) == grid);

  click(*parts.list_button, parts.list_button->rect().center());
  CHECK(process_events_until([&] { return !parts.list->shows_cells(); }));
  const auto list = settled_shape(window, parts);
  CHECK(list.box.height() == 3 * patchy::ui::recent_row_height() + patchy::ui::kRecentListChrome);
  check_section_fits(list);
  CHECK(list.block.top() > 150);
  CHECK(parts.list->verticalScrollBar()->maximum() == 0);
}

void ui_start_panel_recent_section_fits_a_small_window() {
  using namespace patchy::test::ui;
  GridTestSettings settings;
  settings.set_grid(true);
  const auto recent = seed_recent_pictures(settings, QStringLiteral("small"), 24);

  MainWindow window;
  show_window_empty(window);
  window.resize(800, 800);
  auto parts = panel_parts(window);
  CHECK(process_events_until([&] { return parts.list->count() == 24; }));
  const auto grid = settled_shape(window, parts);
  check_section_fits(grid);
  CHECK(grid.columns >= 2);
  CHECK(grid.rows_in_view >= 1);
  CHECK(parts.list->verticalScrollBar()->maximum() > 0);
  save_widget_artifact("ui_start_panel_section_grid_800", window);
  CHECK(no_clipped_labels(*parts.panel));

  click(*parts.list_button, parts.list_button->rect().center());
  CHECK(process_events_until([&] { return !parts.list->shows_cells(); }));
  const auto list = settled_shape(window, parts);
  check_section_fits(list);
  CHECK(list.rows_in_view >= 3);
  CHECK(parts.list->verticalScrollBar()->maximum() > 0);
  save_widget_artifact("ui_start_panel_section_list_800", window);
  CHECK(no_clipped_labels(*parts.panel));

  // Shorter still: the box gives way, down to one row, and scrolls, inside the panel.
  window.resize(800, 560);
  const auto shorter = settled_shape(window, parts);
  CHECK(shorter.box.height() < list.box.height());
  CHECK(shorter.box.height() >= patchy::ui::recent_row_height());
  CHECK(shorter.box.bottom() < shorter.floor);
  // The update status still has its line there.
  parts.panel->set_update_status(QStringLiteral("Update available: Patchy 9.99."));
  const auto shorter_with_status = settled_shape(window, parts);
  CHECK(shorter_with_status.box.bottom() < shorter_with_status.floor);
  CHECK(shorter_with_status.box.height() >= patchy::ui::recent_row_height());
  CHECK(no_clipped_labels(*parts.panel));
  parts.panel->set_update_status(QString());
}

// --- The buttons beside the header, the chrome, Tab (GitHub issue 750 follow-up) -----------

// New, Clipboard and Open stand in a column right of the header while the panel holds the
// header at its one-line width beside them, else in a row under it. Both sides of the line.
void ui_start_panel_buttons_beside_header_or_under_it() {
  using namespace patchy::test::ui;
  GridTestSettings settings;
  settings.set_grid(true);
  const auto recent = seed_recent_pictures(settings, QStringLiteral("beside"), 24);

  MainWindow window;
  show_window_empty(window);
  window.resize(1280, 860);
  auto parts = panel_parts(window);
  CHECK(process_events_until([&] { return parts.list->count() == 24; }));
  auto* column = window.findChild<QWidget*>(QStringLiteral("startPanelColumn"));
  auto* artwork = window.findChild<QWidget*>(QStringLiteral("startPanelArtwork"));
  auto* tagline = window.findChild<QLabel*>(QStringLiteral("startPanelTagline"));
  auto* github = window.findChild<QLabel*>(QStringLiteral("startPanelHome"));
  auto* new_button = window.findChild<QPushButton*>(QStringLiteral("startPanelNewButton"));
  auto* clipboard = window.findChild<QPushButton*>(QStringLiteral("startPanelClipboardButton"));
  auto* open = window.findChild<QPushButton*>(QStringLiteral("startPanelOpenButton"));
  CHECK(column != nullptr && artwork != nullptr && tagline != nullptr && github != nullptr);
  CHECK(new_button != nullptr && clipboard != nullptr && open != nullptr);
  if (column == nullptr || artwork == nullptr || tagline == nullptr || github == nullptr || new_button == nullptr ||
      clipboard == nullptr || open == nullptr) {
    return;
  }
  const auto rect_in_panel = [&](const QWidget* widget) {
    return QRect(widget->mapTo(parts.panel, QPoint(0, 0)), widget->size());
  };
  const auto one_line = [](const QLabel* label) {
    return label->height() < 2 * QFontMetrics(label->font()).lineSpacing();
  };

  // Beside: one column of equal buttons, in order, right of every header line and within the
  // logo's height, and the grid starts under the header (no row of buttons in between).
  const auto check_beside = [&] {
    const auto grid = settled_shape(window, parts);
    check_section_fits(grid);
    CHECK(parts.panel->buttons_beside_header());
    const auto n = rect_in_panel(new_button);
    const auto c = rect_in_panel(clipboard);
    const auto o = rect_in_panel(open);
    const auto logo = rect_in_panel(artwork);
    CHECK(n.left() == c.left() && c.left() == o.left());
    CHECK(n.width() == c.width() && c.width() == o.width());
    CHECK(n.bottom() < c.top() && c.bottom() < o.top());
    CHECK(n.left() >= rect_in_panel(tagline).right() + 20);
    CHECK(n.left() >= rect_in_panel(github).right() + 20);
    CHECK(n.top() >= logo.top() && o.bottom() <= logo.bottom());
    CHECK(one_line(tagline));
    CHECK(grid.box.top() > logo.bottom());
    CHECK(grid.box.top() - logo.bottom() < 80);
    CHECK(no_clipped_labels(*parts.panel));
    return grid;
  };
  // Under: a centered row, New, Clipboard, Open, under the whole header.
  const auto check_under = [&] {
    const auto grid = settled_shape(window, parts);
    check_section_fits(grid);
    CHECK(!parts.panel->buttons_beside_header());
    const auto n = rect_in_panel(new_button);
    const auto c = rect_in_panel(clipboard);
    const auto o = rect_in_panel(open);
    CHECK(n.top() == c.top() && c.top() == o.top());
    CHECK(n.right() < c.left() && c.right() < o.left());
    CHECK(n.top() > rect_in_panel(artwork).bottom());
    CHECK(n.top() > rect_in_panel(github).bottom());
    CHECK(std::abs((n.left() + o.right()) / 2 - parts.panel->width() / 2) <= 2);
    CHECK(o.bottom() < grid.box.top());
    CHECK(no_clipped_labels(*parts.panel));
    return grid;
  };

  const auto beside_1280 = check_beside();
  std::cout << "[i750] 1280 x 860: buttons beside the header, block " << beside_1280.block.width() << " px, box top "
            << beside_1280.box.top() << ", " << beside_1280.rows_in_view << " whole rows\n";
  save_widget_artifact("ui_start_panel_buttons_beside_header_1280", window);

  // An 800 px window has the room too: the Home Screen hides the panels around it.
  window.resize(800, 800);
  const auto beside_800 = check_beside();
  CHECK(beside_800.panel_width >= 760);
  save_widget_artifact("ui_start_panel_buttons_beside_header_800", window);

  // Find the narrowest panel that keeps the column, then one pixel less: the row, with the
  // header still on one line (the row gives it the panel's whole width).
  const auto set_panel_width = [&](int panel_width) {
    window.resize(window.width() + panel_width - parts.panel->width(), 800);
    process_events_for(20);
  };
  int low = 400;
  int high = parts.panel->width();
  while (high - low > 1) {
    const int middle = (low + high) / 2;
    set_panel_width(middle);
    (parts.panel->buttons_beside_header() ? high : low) = middle;
  }
  set_panel_width(high);
  CHECK(parts.panel->width() == high);
  const auto at_line = check_beside();
  const int header_line = rect_in_panel(github).right() + 1 - rect_in_panel(artwork).left();
  std::cout << "[i750] buttons beside the header from a " << high << " px panel (header " << header_line
            << " px, block " << at_line.block.width() << " px); a " << low << " px panel has the row\n";
  CHECK(high >= 600 && high <= 760);
  save_widget_artifact("ui_start_panel_buttons_beside_header_threshold", window);
  set_panel_width(low);
  CHECK(parts.panel->width() == low);
  const auto under_line = check_under();
  CHECK(one_line(tagline));
  save_widget_artifact("ui_start_panel_buttons_under_header_threshold", window);
  // The row costs height: the column leaves the grid more of it.
  CHECK(under_line.box.top() > at_line.box.top());

  // A small window keeps the row (nothing cut, the header wrapping as it did).
  window.resize(560, 700);
  check_under();
  save_widget_artifact("ui_start_panel_buttons_under_header_560", window);
  // And back: the column again, exactly as before.
  window.resize(1280, 860);
  CHECK(check_beside() == beside_1280);
}

namespace {

struct HomeChrome {
  QToolBar* tool_palette{nullptr};
  QToolBar* options_bar{nullptr};
  QWidget* column{nullptr};
  QWidget* panel{nullptr};
};

HomeChrome home_chrome(MainWindow& window) {
  HomeChrome chrome;
  chrome.tool_palette = window.findChild<QToolBar*>(QStringLiteral("toolPalette"));
  chrome.options_bar = window.findChild<QToolBar*>(QStringLiteral("Options"));
  chrome.column = MainWindowTestAccess::panel_column(window);
  chrome.panel = window.findChild<QWidget*>(QStringLiteral("startPanel"));
  CHECK(chrome.tool_palette != nullptr && chrome.options_bar != nullptr && chrome.column != nullptr &&
        chrome.panel != nullptr);
  return chrome;
}

// The Home Screen: menus only. Every bar the panel column and the status bar hidden.
bool home_chrome_hidden(MainWindow& window, const HomeChrome& chrome) {
  return chrome.panel->isVisible() && window.menuBar()->isVisible() && chrome.tool_palette->isHidden() &&
         chrome.options_bar->isHidden() && chrome.column->isHidden() && window.statusBar()->isHidden() &&
         window.home_screen_chrome_hidden();
}

void open_document(MainWindow& window, const char* name) {
  window.add_document_session(patchy::Document(64, 48, patchy::PixelFormat::rgba8()), QString::fromLatin1(name));
  QApplication::processEvents();
}

void close_documents(MainWindow& window) {
  while (MainWindowTestAccess::session_count(window) > 0) {
    CHECK(MainWindowTestAccess::close_document_tab(window, 0));
    QApplication::processEvents();
  }
  QApplication::processEvents();
}

}  // namespace

// The tool palette, the options bar, the panel column and the status bar hide while the Home
// Screen shows and come back when a document opens. Hide Panels, the user's own bars, a
// screen mode on the way and the stored layout are all left as the user had them.
void ui_home_screen_hides_the_panels_until_a_document_opens() {
  using namespace patchy::test::ui;
  // The layout the windows below store when they close (write_panel_layout's keys): cleared
  // first and put back at the end, so no later test reads it.
  std::vector<std::unique_ptr<SettingsValueRestorer>> layout_keys;
  {
    auto store = patchy::ui::app_settings();
    for (const auto* key : {"window/panelLayoutVersion", "window/hiddenPanels", "window/collapsedPanels",
                            "window/frontPanel", "window/frontPanels", "window/panelColumnWidth",
                            "window/panelSplitterState", "window/panelOrder", "window/panelGroups",
                            "window/showPanelTitles"}) {
      layout_keys.push_back(std::make_unique<SettingsValueRestorer>(QString::fromLatin1(key)));
      store.remove(QString::fromLatin1(key));
    }
    store.sync();
  }
  // Offscreen runs keep no layout unless asked (panel_layout_persists).
  EnvironmentGuard layout_guard("PATCHY_PANEL_LAYOUT", QStringLiteral("1"));
  {
    MainWindow window;
    show_window_empty(window);
    window.resize(1280, 860);
    QApplication::processEvents();
    const auto chrome = home_chrome(window);
    auto* hide_panels = require_action(window, "viewHidePanelsAction");
    CHECK(home_chrome_hidden(window, chrome));
    CHECK(!window.panels_hidden() && !hide_panels->isChecked());
    // Nothing is left of the bars: the tab area (and the Home Screen over it) starts right
    // under the menus.
    const auto under_menus = [&window] {
      const auto* menus = window.menuWidget() != nullptr ? window.menuWidget() : window.menuBar();
      return menus->mapTo(&window, QPoint(0, menus->height())).y();
    };
    const auto tab_area_top = [&window] {
      auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
      return tabs->mapTo(&window, QPoint(0, 0)).y();
    };
    // Measured after a grab, which lays the window out as a paint does: a bar hidden before
    // the window first showed kept its strip in QMainWindow's layout until then.
    const auto image = window.grab().toImage();
    std::cout << "[i750] Home Screen: menus end at y " << under_menus() << ", tab area at y " << tab_area_top()
              << "\n";
    CHECK(tab_area_top() - under_menus() <= 2);
    const auto panel_background = chrome.panel->grab().toImage().pixelColor(4, 4);
    for (const int below : {4, 24, 44}) {
      CHECK(image.pixelColor(window.width() / 2, under_menus() + below) == panel_background);
    }
    save_widget_artifact("ui_home_screen_hides_the_panels", window);

    // A document opened from a file: everything back, the column at a real width.
    const auto small = write_png(scratch_file(QStringLiteral("home-chrome-small.png")), QColor(200, 120, 40),
                                 QSize(120, 80));
    MainWindowTestAccess::open_document_path(window, small);
    QApplication::processEvents();
    process_events_for(50);
    CHECK(!window.home_screen_chrome_hidden());
    CHECK(chrome.tool_palette->isVisible() && chrome.options_bar->isVisible() && chrome.column->isVisible());
    CHECK(window.statusBar()->isVisible());
    CHECK(chrome.column->width() >= 200);
    const int column_width = chrome.column->width();
    {
      // The document opens centered in the view it gets with the bars back, as in a window
      // that always showed them.
      auto* canvas = require_canvas(window);
      const auto middle = canvas->widget_position_for_document_point(QPoint(60, 40));
      const auto area = canvas->view_content_rect();
      std::cout << "[i750] small file opened from the Home Screen: its middle at " << middle.x() << ','
                << middle.y() << ", the view's at " << area.center().x() << ',' << area.center().y() << "\n";
      CHECK(std::abs(middle.x() - area.center().x()) <= 2);
      CHECK(std::abs(middle.y() - area.center().y()) <= 2);
    }
    save_widget_artifact("ui_home_screen_panels_back_with_a_document", window);

    // The last document closed: hidden again; another one opened: back, same column width.
    close_documents(window);
    CHECK(home_chrome_hidden(window, chrome));
    open_document(window, "Home chrome again");
    process_events_for(50);
    CHECK(chrome.tool_palette->isVisible() && chrome.column->isVisible() && window.statusBar()->isVisible());
    CHECK(chrome.column->width() == column_width);

    // Hide Panels (Tab) stays the user's: hidden before the Home Screen, still hidden after it,
    // with the status bar back as Hide Panels leaves it.
    window.set_panels_hidden(true);
    QApplication::processEvents();
    CHECK(chrome.tool_palette->isHidden() && chrome.column->isHidden() && window.statusBar()->isVisible());
    close_documents(window);
    CHECK(home_chrome_hidden(window, chrome));
    CHECK(window.panels_hidden() && hide_panels->isChecked());
    open_document(window, "Hidden panels kept");
    CHECK(window.panels_hidden() && hide_panels->isChecked());
    CHECK(chrome.tool_palette->isHidden() && chrome.options_bar->isHidden() && chrome.column->isHidden());
    CHECK(window.statusBar()->isVisible() && !window.home_screen_chrome_hidden());

    // View > Hide Panels on the Home Screen changes what the next document gets, nothing on
    // the Home Screen itself.
    close_documents(window);
    hide_panels->trigger();
    QApplication::processEvents();
    CHECK(!window.panels_hidden() && !hide_panels->isChecked());
    CHECK(home_chrome_hidden(window, chrome));
    open_document(window, "Panels shown again");
    CHECK(chrome.tool_palette->isVisible() && chrome.options_bar->isVisible() && chrome.column->isVisible());
    CHECK(chrome.column->width() == column_width);

    // A bar the user hid stays hidden through the Home Screen.
    chrome.options_bar->toggleViewAction()->trigger();
    QApplication::processEvents();
    CHECK(chrome.options_bar->isHidden());
    close_documents(window);
    CHECK(home_chrome_hidden(window, chrome));
    open_document(window, "Options bar hidden");
    CHECK(chrome.options_bar->isHidden() && chrome.tool_palette->isVisible());
    // Window > Tool Options picked on the Home Screen is the user's choice for that bar: it
    // shows there, and stays with the document.
    close_documents(window);
    chrome.options_bar->toggleViewAction()->trigger();
    QApplication::processEvents();
    CHECK(chrome.options_bar->isVisible() && chrome.tool_palette->isHidden());
    open_document(window, "Options bar back");
    CHECK(chrome.options_bar->isVisible() && chrome.tool_palette->isVisible());

    // A screen mode entered and left on the Home Screen: Standard keeps the user's bars, and
    // the Home Screen still hides them.
    close_documents(window);
    window.set_screen_mode(MainWindow::ScreenMode::FullScreenWithMenus);
    process_events_for(50);
    CHECK(home_chrome_hidden(window, chrome));
    window.set_screen_mode(MainWindow::ScreenMode::Standard);
    process_events_for(50);
    CHECK(window.screen_mode() == MainWindow::ScreenMode::Standard);
    CHECK(home_chrome_hidden(window, chrome));
    open_document(window, "After a screen mode");
    CHECK(chrome.tool_palette->isVisible() && chrome.options_bar->isVisible() && chrome.column->isVisible());
    CHECK(window.statusBar()->isVisible());
    close_documents(window);
    CHECK(home_chrome_hidden(window, chrome));
    // Closed on the Home Screen: the layout it stores is the user's, not the Home Screen's.
    window.close();
    QApplication::processEvents();
  }
  {
    const auto stored = patchy::ui::app_settings().value(QStringLiteral("window/hiddenPanels")).toStringList();
    CHECK(!stored.contains(QStringLiteral("toolPalette")));
    CHECK(!stored.contains(QStringLiteral("Options")));
  }
  {
    // The next start: the Home Screen hides them again, and a document shows them.
    MainWindow window;
    show_window_empty(window);
    const auto chrome = home_chrome(window);
    CHECK(home_chrome_hidden(window, chrome));
    open_document(window, "Next start");
    process_events_for(50);
    CHECK(chrome.tool_palette->isVisible() && chrome.options_bar->isVisible() && chrome.column->isVisible());
    CHECK(window.statusBar()->isVisible());
    CHECK(chrome.column->width() >= 200);
  }
}

// Tab on the Home Screen moves to the next of its controls, as Shift+Tab moves back, instead
// of toggling Hide Panels; with a document open Tab toggles Hide Panels as before.
void ui_home_screen_tab_moves_focus_between_its_controls() {
  using namespace patchy::test::ui;
  GridTestSettings settings;
  settings.set_grid(true);
  const auto recent = seed_recent_pictures(settings, QStringLiteral("tab"), 6);

  MainWindow window;
  show_window_empty(window);
  window.resize(1280, 860);
  auto parts = panel_parts(window);
  CHECK(process_events_until([&] { return parts.list->count() == 6; }));
  auto* hide_panels = require_action(window, "viewHidePanelsAction");
  auto* new_button = window.findChild<QPushButton*>(QStringLiteral("startPanelNewButton"));
  auto* open = window.findChild<QPushButton*>(QStringLiteral("startPanelOpenButton"));
  CHECK(new_button != nullptr && open != nullptr);
  CHECK(hide_panels->shortcuts().contains(QKeySequence(Qt::Key_Tab)));
  CHECK(window.hotkey_registry().find_command(QStringLiteral("view.hide_panels")) != nullptr);
  // The panel opens with the filter focused.
  CHECK(process_events_until([&] { return QApplication::focusWidget() == parts.filter; }));

  const auto press = [&](Qt::KeyboardModifiers modifiers) {
    auto* focus = QApplication::focusWidget();
    CHECK(focus != nullptr);
    if (focus != nullptr) {
      QTest::keyClick(focus, Qt::Key_Tab, modifiers);
    }
    process_events_for(10);
    return QApplication::focusWidget();
  };
  auto* clear = window.findChild<QToolButton*>(QStringLiteral("startPanelRecentClearButton"));
  auto* credit = window.findChild<QLabel*>(QStringLiteral("startPanelCredit"));
  auto* home = window.findChild<QLabel*>(QStringLiteral("startPanelHome"));
  CHECK(clear != nullptr && credit != nullptr && home != nullptr);
  // Enter on a link opens it: caught here, no browser.
  QStringList activated;
  for (auto* label : {credit, home}) {
    label->setOpenExternalLinks(false);
    QObject::connect(label, &QLabel::linkActivated, &window,
                     [&activated](const QString& address) { activated << address; });
  }
  // Once round the panel from the filter. Each stop shows that it has the keyboard: a link is
  // outlined (Qt selects its text for that) the moment its label is reached, and only then.
  const auto walk = [&](Qt::KeyboardModifiers modifiers) {
    QList<QWidget*> stops;
    for (int step = 0; step < 20; ++step) {
      auto* focus = press(modifiers);
      CHECK(focus != nullptr && parts.panel->isAncestorOf(focus));
      CHECK(!window.panels_hidden() && !hide_panels->isChecked());
      CHECK(credit->selectedText() == (focus == credit ? QStringLiteral("rtsoft.com") : QString()));
      CHECK(home->selectedText() == (focus == home ? QStringLiteral("SethRobinson/Patchy") : QString()));
      if (focus == credit || focus == home) {
        QTest::keyClick(focus, Qt::Key_Return);
      }
      CHECK(parts.list->keyboard_path() == (focus == parts.list ? recent[0] : QString()));
      // The List and Grid pair is one stop, as a button group is in Qt (the arrow keys move
      // inside it): whichever of the two last had the keyboard.
      stops << (focus == parts.grid_button ? parts.list_button : focus);
      if (focus == parts.filter) {
        break;
      }
    }
    return stops;
  };
  const auto forward = walk(Qt::NoModifier);
  std::cout << "[i750] Tab stops on the Home Screen:";
  for (const auto* stop : forward) {
    std::cout << ' ' << stop->objectName().toStdString();
  }
  std::cout << "\n";
  // Sort and its direction (GitHub issue 793), the pair, the recent files, the header's links,
  // New and Open (Clipboard is off with no image on the clipboard), Clear, and the filter again.
  auto* sort = window.findChild<QToolButton*>(QStringLiteral("startPanelRecentSortButton"));
  auto* direction = window.findChild<QToolButton*>(QStringLiteral("startPanelRecentSortDirectionButton"));
  CHECK(sort != nullptr && direction != nullptr);
  CHECK(forward == (QList<QWidget*>{sort, direction, parts.list_button, parts.list, credit, home, new_button, open,
                                    clear, parts.filter}));
  CHECK(activated == QStringList({QStringLiteral("https://rtsoft.com"),
                                  QStringLiteral("https://github.com/SethRobinson/Patchy")}));
  // Shift+Tab walks the same stops backwards.
  activated.clear();
  QList<QWidget*> reversed(forward.rbegin() + 1, forward.rend());
  reversed << parts.filter;
  CHECK(walk(Qt::ShiftModifier) == reversed);
  CHECK(activated.size() == 2);
  // Every button can hold it: the List and Grid buttons, New and Clear.
  for (auto* button : {static_cast<QWidget*>(parts.list_button), static_cast<QWidget*>(parts.grid_button),
                       static_cast<QWidget*>(new_button), static_cast<QWidget*>(clear)}) {
    button->setFocus(Qt::TabFocusReason);
    QApplication::processEvents();
    CHECK(button->hasFocus());
  }
  CHECK(!window.panels_hidden());

  // The panel itself holding the keyboard (a click on its background, or Escape in the
  // filter): Tab goes on to a control, not to Hide Panels.
  parts.panel->setFocus(Qt::OtherFocusReason);
  QApplication::processEvents();
  auto* after_background = press(Qt::NoModifier);
  CHECK(after_background != nullptr && parts.panel->isAncestorOf(after_background));
  CHECK(!window.panels_hidden());

  // With a document open, Tab on the canvas toggles Hide Panels as before.
  window.add_document_session(patchy::Document(64, 48, patchy::PixelFormat::rgba8()), QStringLiteral("Tab"));
  QApplication::processEvents();
  auto* canvas = require_canvas(window);
  canvas->setFocus();
  QTest::keyClick(canvas, Qt::Key_Tab);
  process_events_for(50);
  CHECK(window.panels_hidden() && hide_panels->isChecked());
  canvas->setFocus();
  QTest::keyClick(canvas, Qt::Key_Tab);
  process_events_for(50);
  CHECK(!window.panels_hidden());
}

// The List and Grid buttons look like buttons when not checked, and the focused control is
// the only one with the accent outline: New's own border is its fill color.
void ui_start_panel_view_buttons_and_new_show_focus_only_when_focused() {
  using namespace patchy::test::ui;
  GridTestSettings settings;
  settings.set_grid(true);
  const auto recent = seed_recent_pictures(settings, QStringLiteral("focus"), 4);
  const auto run = [&](bool light) {
    MainWindow window;
    show_window_empty(window);
    window.resize(1280, 860);
    auto parts = panel_parts(window);
    CHECK(process_events_until([&] { return parts.list->count() == 4; }));
    auto* new_button = window.findChild<QPushButton*>(QStringLiteral("startPanelNewButton"));
    CHECK(new_button != nullptr);
    if (new_button == nullptr) {
      return;
    }
    const auto& palette = patchy::ui::theme();
    // The middle of a button's top edge is its border line.
    const auto border = [](QWidget& widget) {
      const auto image = widget.grab().toImage();
      return image.pixelColor(image.width() / 2, 0);
    };
    const auto background = parts.panel->grab().toImage().pixelColor(4, parts.panel->height() / 2);
    const auto suffix = std::string(light ? "_light" : "");

    parts.filter->setFocus(Qt::OtherFocusReason);
    QApplication::processEvents();
    CHECK(parts.grid_button->isChecked() && !parts.list_button->isChecked());
    // Unchecked List: a button's border, not the panel's background showing through.
    const auto list_border = border(*parts.list_button);
    std::cout << "[i750] " << (light ? "light" : "dark") << ": List border " << list_border.name().toStdString()
              << ", panel " << background.name().toStdString() << ", field border "
              << palette.field_border.name().toStdString() << "\n";
    CHECK(near_color(list_border, palette.field_border, 16));
    CHECK(!near_color(list_border, background, 10));
    // Nothing but the filter has the accent: not New, not the view buttons.
    CHECK(near_color(border(*new_button), palette.primary_bg, 16));
    CHECK(!near_color(border(*new_button), palette.accent_bright, 30));
    CHECK(!near_color(border(*parts.grid_button), palette.accent_bright, 30));
    auto* pair = parts.list_button->parentWidget();
    const auto pair_rect = parts.list_button->geometry().united(parts.grid_button->geometry()).adjusted(-6, -6, 6, 6);
    save_image_artifact("ui_start_panel_view_buttons_unfocused" + suffix, pair->grab(pair_rect).toImage());

    for (auto* button : {static_cast<QWidget*>(parts.list_button), static_cast<QWidget*>(parts.grid_button),
                         static_cast<QWidget*>(new_button)}) {
      button->setFocus(Qt::TabFocusReason);
      QApplication::processEvents();
      CHECK(near_color(border(*button), palette.accent_bright, 24));
    }
    parts.list_button->setFocus(Qt::TabFocusReason);
    QApplication::processEvents();
    save_image_artifact("ui_start_panel_view_buttons_list_focused" + suffix, pair->grab(pair_rect).toImage());
    CHECK(!near_color(border(*new_button), palette.accent_bright, 30));
  };
  run(false);
  {
    ColorSchemeRestorer light(patchy::ui::ColorSchemePreference::Light);
    QApplication::processEvents();
    run(true);
  }
}

// The Home Screen holds the window open at the width its content needs (Seth, November 29,
// 2026: with the bars and panels hidden it could be dragged to a sliver). The floor is the
// panel's own minimum, so the button row and the filter row fit whole there; a document puts
// the window's usual minimum back.
void ui_home_screen_keeps_a_minimum_width() {
  using namespace patchy::test::ui;
  GridTestSettings settings;
  settings.set_grid(true);
  const auto recent = seed_recent_pictures(settings, QStringLiteral("floor"), 6);
  SettingsValueRestorer restore_geometry(QStringLiteral("window/normalGeometry"));
  SettingsValueRestorer restore_maximized(QStringLiteral("window/maximized"));

  // What the window's minimum is with a document, as it always was.
  QSize document_minimum;
  {
    MainWindow reference;
    show_window(reference);
    process_events_for(50);
    document_minimum = reference.minimumSize();
  }

  MainWindow window;
  show_window_empty(window);
  window.resize(1280, 860);
  auto parts = panel_parts(window);
  CHECK(process_events_until([&] { return parts.list->count() == 6; }));
  auto* tabs = parts.tabs;
  const auto floor = parts.panel->minimumSizeHint();
  std::cout << "[i750] Home Screen floor " << floor.width() << " x " << floor.height() << ", window minimum "
            << window.minimumSize().width() << " x " << window.minimumSize().height() << ", with a document "
            << document_minimum.width() << " x " << document_minimum.height() << "\n";
  CHECK(floor.width() >= 300 && floor.width() <= 480);
  CHECK(tabs->minimumSize().width() >= floor.width());
  CHECK(window.minimumSize().width() >= floor.width());

  // Dragged as narrow as it goes: it stops at the floor, the buttons in their row under the
  // header (the floor is below the width the column beside the header needs) and nothing cut.
  window.resize(120, 860);
  process_events_for(50);
  std::cout << "[i750] narrowest Home Screen: window " << window.width() << " px, panel " << parts.panel->width()
            << " px\n";
  CHECK(window.width() == window.minimumSize().width());
  CHECK(parts.panel->width() >= floor.width());
  CHECK(!parts.panel->buttons_beside_header());
  CHECK(no_clipped_labels(*parts.panel));
  const auto inside_panel = [&](QWidget* widget, int wanted_width) {
    const QRect rect(widget->mapTo(parts.panel, QPoint(0, 0)), widget->size());
    const bool fits = rect.left() >= 0 && rect.right() < parts.panel->width() && widget->width() >= wanted_width;
    if (!fits) {
      std::cout << "[i750]   cut: " << widget->objectName().toStdString() << " at " << rect.left() << " width "
                << widget->width() << " (wants " << wanted_width << ")\n";
    }
    return fits;
  };
  for (const char* name : {"startPanelNewButton", "startPanelClipboardButton", "startPanelOpenButton"}) {
    auto* button = window.findChild<QPushButton*>(QLatin1String(name));
    CHECK(button != nullptr && inside_panel(button, button->sizeHint().width()));
  }
  CHECK(inside_panel(parts.filter, parts.filter->minimumWidth()));
  auto* clear_button = window.findChild<QToolButton*>(QStringLiteral("startPanelRecentClearButton"));
  CHECK(clear_button != nullptr && inside_panel(clear_button, clear_button->sizeHint().width()));
  CHECK(inside_panel(parts.list_button, parts.list_button->sizeHint().width()));
  CHECK(inside_panel(parts.grid_button, parts.grid_button->sizeHint().width()));
  CHECK(parts.list->width() > 0 && parts.list->height() >= patchy::ui::recent_row_height());
  save_widget_artifact("ui_home_screen_minimum_width", window);

  // Short too: the block and one row of recent files.
  window.resize(window.width(), 120);
  process_events_for(50);
  std::cout << "[i750] shortest Home Screen: window " << window.height() << " px, panel " << parts.panel->height()
            << " px\n";
  CHECK(parts.panel->height() >= floor.height());
  CHECK(no_clipped_labels(*parts.panel));
  window.resize(1280, 860);
  process_events_for(20);

  // A document: the window's usual minimum. Closed again: the floor.
  MainWindowTestAccess::create_default_document(window);
  process_events_for(50);
  std::cout << "[i750] with a document again: window minimum " << window.minimumSize().width() << " x "
            << window.minimumSize().height() << std::endl;
  // (The height floor depends on the window's own size through the panel column's floors.)
  CHECK(window.minimumSize().width() == document_minimum.width());
  CHECK(tabs->minimumSize() == QSize(0, 0));
  CHECK(MainWindowTestAccess::close_document_tab(window, 0));
  CHECK(process_events_until([&] { return parts.panel->isVisible(); }));
  CHECK(tabs->minimumSize().width() >= floor.width());
  CHECK(process_events_until([&] { return window.minimumSize().width() >= floor.width(); }));
  window.close();
  QApplication::processEvents();

  // A window saved narrower than the floor opens at the floor.
  {
    auto store = patchy::ui::app_settings();
    store.setValue(QStringLiteral("window/normalGeometry"), QRect(60, 60, 200, 700));
    store.setValue(QStringLiteral("window/maximized"), false);
    store.sync();
  }
  MainWindow narrow;
  narrow.show();
  QApplication::processEvents();
  auto* narrow_panel = narrow.findChild<StartPanel*>(QStringLiteral("startPanel"));
  CHECK(narrow_panel != nullptr);
  if (narrow_panel != nullptr) {
    std::cout << "[i750] saved 200 px wide, opens " << narrow.width() << " px wide\n";
    // The window takes the final floor from its layout a turn of the event loop after it shows:
    // on macOS it opens 417 px wide, under the floor of 436, and has it one turn later.
    CHECK(process_events_until([&] { return narrow.width() >= narrow_panel->minimumSizeHint().width(); }));
    CHECK(no_clipped_labels(*narrow_panel));
  }
}

// The grid is what a profile that never chose gets (GitHub issue 750 follow-up).
void ui_start_panel_recent_files_open_in_grid_by_default() {
  using namespace patchy::test::ui;
  GridTestSettings settings;
  const auto key = QStringLiteral("startPanel/recentFilesGridView");
  QStringList recent;
  recent << write_png(scratch_file(QStringLiteral("default-one.png")), QColor(200, 50, 50))
         << write_png(scratch_file(QStringLiteral("default-two.png")), QColor(50, 170, 70))
         << write_png(scratch_file(QStringLiteral("default-three.png")), QColor(60, 90, 210));
  settings.set_recent(recent);
  {
    auto store = patchy::ui::app_settings();
    store.remove(key);
    store.sync();
  }
  CHECK(patchy::ui::kDefaultStartPanelRecentGridView);
  CHECK(patchy::ui::stored_start_panel_recent_grid_view());

  {
    // A fresh profile: the grid, with nothing pressed, and looking does not write the key.
    MainWindow window;
    show_window_empty(window);
    window.resize(1280, 860);
    auto parts = panel_parts(window);
    CHECK(process_events_until([&] { return parts.list->count() == 3; }));
    CHECK(parts.panel->recent_grid_view());
    CHECK(parts.grid_button->isChecked() && !parts.list_button->isChecked());
    CHECK(parts.list->shows_cells());
    CHECK(all_thumbnails_settled(parts));
    CHECK(parts.panel->recent_thumbnails().state(recent[0]) == RecentThumbnailState::ready);
    CHECK(!patchy::ui::app_settings().contains(key));
    save_widget_artifact("ui_start_panel_recent_grid_by_default", window);

    // Choosing the list is remembered as an explicit false.
    click(*parts.list_button, parts.list_button->rect().center());
    CHECK(!parts.panel->recent_grid_view());
    CHECK(patchy::ui::app_settings().contains(key));
    CHECK(!patchy::ui::app_settings().value(key).toBool());
  }
  {
    // The list survives a restart, and the grid chosen again is stored as true.
    MainWindow window;
    show_window_empty(window);
    auto parts = panel_parts(window);
    CHECK(process_events_until([&] { return parts.list->count() == 3; }));
    CHECK(!parts.panel->recent_grid_view());
    CHECK(parts.list_button->isChecked());
    CHECK(!parts.list->shows_cells());
    click(*parts.grid_button, parts.grid_button->rect().center());
    CHECK(parts.panel->recent_grid_view());
    CHECK(patchy::ui::app_settings().contains(key));
    CHECK(patchy::ui::app_settings().value(key).toBool());
  }
  {
    MainWindow window;
    show_window_empty(window);
    auto parts = panel_parts(window);
    CHECK(process_events_until([&] { return parts.list->count() == 3; }));
    CHECK(parts.panel->recent_grid_view());
    CHECK(parts.list->shows_cells());
  }
}

// --- Startup: nothing for the grid runs before the first paint (docs/startup-performance.md) ---

void ui_start_panel_grid_does_no_thumbnail_work_before_its_first_paint() {
  using namespace patchy::test::ui;
  GridTestSettings settings;
  settings.set_grid(true);
  const auto recent = seed_recent_pictures(settings, QStringLiteral("startup"), 200);
  CHECK(recent.size() == 200);
  // A picture no recent entry owns: the sweep that removes it is housekeeping for later.
  const auto orphan =
      QDir(patchy::ui::recent_thumbnails_directory()).filePath(QString(40, QLatin1Char('a')) + QStringLiteral(".png"));
  CHECK(QDir().mkpath(QFileInfo(orphan).absolutePath()));
  write_png(orphan, QColor(1, 2, 3), QSize(8, 8));

  MainWindow window;
  auto* panel = window.findChild<StartPanel*>(QStringLiteral("startPanel"));
  CHECK(panel != nullptr);
  CHECK(panel->recent_grid_view());
  auto& thumbnails = panel->recent_thumbnails();
  // Built with Grid on and a full list: no picture was asked for, no worker was started and
  // the folder sweep is not queued. The zero-timer startup tasks change none of that.
  CHECK(thumbnails.requests_made() == 0);
  CHECK(thumbnails.loads_in_flight() == 0);
  CHECK(!thumbnails.busy());
  QApplication::processEvents();
  QApplication::processEvents();
  CHECK(thumbnails.requests_made() == 0);
  CHECK(!thumbnails.busy());
  CHECK(QFileInfo::exists(orphan));

  show_window_empty(window);
  window.resize(1280, 860);
  auto parts = panel_parts(window);
  CHECK(process_events_until([&] { return parts.list->count() == 200; }));
  (void)settled_shape(window, parts);
  parts.list->viewport()->repaint();
  // After the first paint only the cells in view were asked for: a dozen or so, not 200.
  int in_view = 0;
  for (int row = 0; row < parts.list->count(); ++row) {
    if (parts.list->visualItemRect(parts.list->item(row)).intersects(parts.list->viewport()->rect())) {
      ++in_view;
    }
  }
  CHECK(in_view > 0 && in_view < 40);
  CHECK(thumbnails.requests_made() > 0);
  CHECK(thumbnails.requests_made() <= in_view);
  CHECK(all_thumbnails_settled(parts));
  CHECK(process_events_until([&] { return thumbnails.loads_in_flight() == 0; }, 8000));
  CHECK(thumbnails.requests_made() <= in_view);

  // An arriving picture repaints its own cell: the list finds the row by its path.
  CHECK(parts.list->update_path(recent[0]));
  CHECK(!parts.list->update_path(QStringLiteral("C:/no/such/recent/file.png")));

  // The sweep runs by itself once startup is well over.
  CHECK(process_events_until([&] { return !QFileInfo::exists(orphan); },
                             patchy::ui::kRecentThumbnailSweepDelayMs + 8000));
  CHECK(QFileInfo::exists(patchy::ui::recent_thumbnail_cache_file(recent[0])));
}

void ui_recent_thumbnails_folder_stays_inside_an_isolated_settings_folder() {
  // A run with its own settings folder has its own recent list; its pictures, and the sweep
  // that deletes the ones no entry owns, must stay out of the user's real folder.
  const auto isolated = scratch_file(QStringLiteral("isolated-settings"));
  {
    EnvironmentGuard no_override("PATCHY_RECENT_THUMBNAILS_DIR", QString());
    EnvironmentGuard settings_root("PATCHY_SETTINGS_DIR", isolated);
    CHECK(patchy::ui::recent_thumbnails_directory() ==
          QDir(isolated).absoluteFilePath(QStringLiteral("RTsoft/Patchy/recent-thumbnails")));
    // The explicit folder still wins.
    const auto chosen = scratch_file(QStringLiteral("chosen-thumbnails"));
    EnvironmentGuard override_dir("PATCHY_RECENT_THUMBNAILS_DIR", chosen);
    CHECK(patchy::ui::recent_thumbnails_directory() == QDir(chosen).absolutePath());
  }
  // Back to this process's own folder, set by the test runner.
  CHECK(patchy::ui::recent_thumbnails_directory() ==
        QDir(qEnvironmentVariable("PATCHY_RECENT_THUMBNAILS_DIR")).absolutePath());
}

}  // namespace

// --- A picture for every kind Patchy opens (GitHub issue 750 follow-up 4) -----------------------

const char* const kSvgText =
    "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"40\" height=\"20\" viewBox=\"0 0 40 20\">"
    "<rect width=\"40\" height=\"20\" fill=\"#2060d0\"/></svg>";

void ui_recent_thumbnails_picture_every_kind_patchy_opens() {
  using namespace patchy::test::ui;
  const auto cache_dir = fresh_cache_dir(QStringLiteral("kinds-cache"));
  EnvironmentGuard cache_guard("PATCHY_RECENT_THUMBNAILS_DIR", cache_dir);
  const auto root = scratch_file(QStringLiteral("kinds"));
  CHECK(QDir().mkpath(root));
  const auto in_root = [&](const char* name) { return root + QLatin1Char('/') + QString::fromLatin1(name); };

  RecentThumbnailCache cache;
  const int reads_before = patchy::ui::recent_thumbnail_document_reads_for_testing();

  // Kinds Patchy's own reader opens and composites: the picture has the reader's canvas.
  struct ReaderKind {
    const char* format_dir;
    const char* fixture;
    const char* extension;
  };
  const std::vector<ReaderKind> reader_kinds{
      {"xcf", "plain-rgba.xcf", "xcf"},   {"xcf", "groups.xcf", "xcf"},
      {"xcf", "compressed.xcf", "xcf"},   {"xcf", "gegl-effects.xcf", "xcf"},
      {"af", "tiny-rgba8.af", "af"},      {"aseprite", "aseprite-layered.aseprite", "aseprite"},
      {"avif", "frames.avif", "avif"},    {"dds", "pillow-dxt5-16x16.dds", "dds"},
      {"jxl", "conformance-patches-lossless.jxl", "jxl"},
      {"rttex", "rgba-64x32.rttex", "rttex"},
  };
  int slow_kinds = 0;
  for (const auto& kind : reader_kinds) {
    const auto path = copy_fixture(kind.format_dir, kind.fixture, in_root(kind.fixture));
    stored_picture(cache, path, reader_canvas(path, kind.extension));
    ++slow_kinds;
  }
  CHECK(patchy::ui::recent_thumbnail_document_reads_for_testing() == reads_before + slow_kinds);

  // Kinds whose decoder the platform supplies: a picture wherever Patchy itself can open the file.
  for (const auto& kind :
       std::vector<ReaderKind>{{"heif", "quadrants.heic", "heic"}, {"jxr", "hdr-ramp.jxr", "jxr"}}) {
    const auto path = copy_fixture(kind.format_dir, kind.fixture, in_root(kind.fixture));
    QSize canvas;
    try {
      canvas = reader_canvas(path, kind.extension);
    } catch (const std::exception&) {
      // No decoder on this machine: Patchy cannot open the file either.
    }
    if (!canvas.isEmpty()) {
      stored_picture(cache, path, canvas);
    } else if (settled_state(cache, path) == RecentThumbnailState::ready) {
      CHECK(has_visible_pixel(*cache.image(path)));  // Qt's own plug-in read it
    } else if (std::string_view(kind.extension) == "heic") {
      // A missing HEIF codec can be installed later: no marker, so the next start looks again.
      CHECK(wait_until_idle(cache));
      CHECK(!QFileInfo::exists(marker_file(path)));
    }
  }

  // Flat kinds written here with Patchy's own writers: 32-bit float (EXR, Radiance HDR) and
  // JPEG 2000. A float picture is display-encoded, so the color comes back.
  QImage flat(96, 48, QImage::Format_RGBA8888);
  flat.fill(QColor(200, 90, 40));
  const auto flat_document = patchy::ui::document_from_qimage(flat, "Background");
  for (const char* extension : {"exr", "hdr", "jp2", "tga", "pcx", "bmp"}) {
    const auto* handler = patchy::builtin_format_registry().find_by_extension(extension);
    CHECK(handler != nullptr && handler->can_write());
    const auto path = write_bytes(in_root("written.") + QString::fromLatin1(extension), handler->write(flat_document));
    const auto stored = stored_picture(cache, path, QSize(96, 48));
    if (!near_color(center_color(stored), QColor(200, 90, 40), 16)) {
      std::cerr << extension << " picture center is " << center_color(stored).name().toStdString() << std::endl;
      CHECK(false);
    }
  }

  // A PSD saved without a thumbnail resource: the composite the file ends with.
  {
    const auto path = write_bytes(in_root("no-thumbnail.psd"), patchy::psd::DocumentIo::write_layered_rgb8(flat_document));
    const auto stored = stored_picture(cache, path, QSize(96, 48));
    CHECK(near_color(center_color(stored), QColor(200, 90, 40), 16));
  }

  // SVG, plain and compressed: drawn at the stored size, however small the file says it is.
  for (const auto& path : {write_bytes(in_root("icon.svg"), QByteArray(kSvgText)),
                           write_bytes(in_root("icon.svgz"), gzip_bytes(QByteArray(kSvgText)))}) {
    const auto stored = stored_picture(cache, path, QSize(40, 20));
    CHECK(stored.width() == patchy::ui::kRecentThumbnailStoredSide);
    CHECK(near_color(center_color(stored), QColor(0x20, 0x60, 0xd0)));
  }
  stored_picture(cache, copy_fixture("svg", "hot_air_balloons_cc0.svg", in_root("balloons.svg")), QSize());

#ifdef PATCHY_HAVE_QT_PDF
  // PDF: page 1, by position, whatever the other pages hold.
  {
    const auto path = write_pdf(in_root("three-pages.pdf"), {QColor(210, 40, 40), QColor(40, 40, 210), QColor(40, 180, 40)});
    const auto stored = stored_picture(cache, path, QSize(400, 200));
    CHECK(near_color(center_color(stored), QColor(210, 40, 40), 16));
    CHECK(stored.width() == patchy::ui::kRecentThumbnailStoredSide);
  }
#endif
  CHECK(QApplication::activeModalWidget() == nullptr);
}

void ui_recent_thumbnails_use_the_preview_a_file_carries() {
  using namespace patchy::test::ui;
  const auto cache_dir = fresh_cache_dir(QStringLiteral("embedded-cache"));
  EnvironmentGuard cache_guard("PATCHY_RECENT_THUMBNAILS_DIR", cache_dir);
  const auto root = scratch_file(QStringLiteral("embedded"));
  CHECK(QDir().mkpath(root));
  const auto in_root = [&](const char* name) { return root + QLatin1Char('/') + QString::fromLatin1(name); };
  const QColor merged(40, 190, 70);
  const QColor small(200, 60, 160);

  RecentThumbnailCache cache;
  const int reads_before = patchy::ui::recent_thumbnail_document_reads_for_testing();

  // OpenRaster and Krita: the application's own render of the whole image, straight from the
  // zip. These files hold nothing else, so no reader could have opened them.
  const auto ora = write_container(in_root("merged.ora"), "image/openraster",
                                   {{"mergedimage.png", to_vector(png_bytes(merged, QSize(300, 100))), true},
                                    {"Thumbnails/thumbnail.png", to_vector(png_bytes(small, QSize(120, 40))), true}});
  CHECK(near_color(center_color(stored_picture(cache, ora, QSize(300, 100))), merged));
  const auto kra = write_container(in_root("merged.kra"), "application/x-krita",
                                   {{"preview.png", to_vector(png_bytes(small, QSize(120, 40))), true},
                                    {"mergedimage.png", to_vector(png_bytes(merged, QSize(300, 100))), true}});
  CHECK(near_color(center_color(stored_picture(cache, kra, QSize(300, 100))), merged));
  // Without the merged image, the small preview each format has.
  const auto ora_small = write_container(in_root("small.ora"), "image/openraster",
                                         {{"Thumbnails/thumbnail.png", to_vector(png_bytes(small, QSize(120, 40))), true}});
  CHECK(near_color(center_color(stored_picture(cache, ora_small, QSize(120, 40))), small));
  const auto kra_small = write_container(in_root("small.kra"), "application/x-krita",
                                         {{"preview.png", to_vector(png_bytes(small, QSize(120, 40))), true}});
  CHECK(near_color(center_color(stored_picture(cache, kra_small, QSize(120, 40))), small));

  // Paint.NET: the thumbnail in the file's header.
  const auto pdn = copy_fixture("pdn", "blend-modes.pdn", in_root("blend-modes.pdn"));
  stored_picture(cache, pdn, reader_canvas(pdn, "pdn"));

  // A committed OpenRaster file with real layers has its merged image too.
  const auto layers = copy_fixture("ora", "python-layers.ora", in_root("python-layers.ora"));
  stored_picture(cache, layers, reader_canvas(layers, "ora"));

  CHECK(patchy::ui::recent_thumbnail_document_reads_for_testing() == reads_before);
}

void ui_recent_thumbnails_camera_raw_and_refused_tiff_use_local_fixtures() {
  using namespace patchy::test::ui;
  const auto raw_fixture = patchy::test::local_format_fixture_path("raw", "nikon_d80.nef");
  const auto tiff_fixture = patchy::test::local_format_fixture_path("tiff-flat", "shapes_lzw_14bps.tif");
  patchy::test::skip_unless_exists(raw_fixture);
  patchy::test::skip_unless_exists(tiff_fixture);
  const auto cache_dir = fresh_cache_dir(QStringLiteral("local-fixture-cache"));
  EnvironmentGuard cache_guard("PATCHY_RECENT_THUMBNAILS_DIR", cache_dir);
  const auto root = scratch_file(QStringLiteral("local-fixture-kinds"));
  CHECK(QDir().mkpath(root));

  RecentThumbnailCache cache;
  // A camera raw: the JPEG the camera embedded, with no develop.
  const int reads_before = patchy::ui::recent_thumbnail_document_reads_for_testing();
  const auto raw = root + QStringLiteral("/nikon_d80.nef");
  QFile::remove(raw);
  CHECK(QFile::copy(patchy::ui::to_qstring(raw_fixture), raw));
  const auto stored = stored_picture(cache, raw, QSize());
  // The D80's sensor is 3:2, whichever way the camera was held.
  CHECK(same_shape(stored.size(), QSize(3, 2)) || same_shape(stored.size(), QSize(2, 3)));
  CHECK(patchy::ui::recent_thumbnail_document_reads_for_testing() == reads_before);

  // A TIFF layout Qt's plug-in refuses: Patchy's flat decoder, as the open path does.
  const auto tiff = root + QStringLiteral("/shapes_lzw_14bps.tif");
  QFile::remove(tiff);
  CHECK(QFile::copy(patchy::ui::to_qstring(tiff_fixture), tiff));
  const auto document = patchy::psd::read_flat_tiff(to_vector(read_bytes(tiff)));
  stored_picture(cache, tiff, QSize(document.width(), document.height()));
}

void ui_recent_thumbnails_damaged_files_get_a_marker_and_no_retry() {
  using namespace patchy::test::ui;
  const auto cache_dir = fresh_cache_dir(QStringLiteral("marker-cache"));
  EnvironmentGuard cache_guard("PATCHY_RECENT_THUMBNAILS_DIR", cache_dir);
  const auto root = scratch_file(QStringLiteral("damaged"));
  CHECK(QDir().mkpath(root));
  const auto in_root = [&](const char* name) { return root + QLatin1Char('/') + QString::fromLatin1(name); };
  const auto fixture_bytes = [](std::string_view format_dir, std::string_view fixture) {
    return read_bytes(patchy::ui::to_qstring(patchy::test::committed_format_fixture_path(format_dir, fixture)));
  };
  const auto cut_in_half = [](const QByteArray& bytes) { return bytes.left(bytes.size() / 2); };

  QStringList damaged;
  // One damaged file per kind a reader or renderer opens: cut off inside its header (a reader
  // that opens what is left of a longer file gives that file its picture, as Patchy would open
  // it), or garbage after the signature.
  damaged << write_bytes(in_root("cut.xcf"), fixture_bytes("xcf", "groups.xcf").left(30));
  damaged << write_bytes(in_root("garbage.xcf"), QByteArray("gimp xcf v011\0", 14) + QByteArray(4000, '\x7f'));
  damaged << write_bytes(in_root("cut.ora"), cut_in_half(fixture_bytes("ora", "python-layers.ora")));
  damaged << write_bytes(in_root("cut.pdn"), fixture_bytes("pdn", "blend-modes.pdn").left(64));
  damaged << write_bytes(in_root("cut.af"), fixture_bytes("af", "tiny-rgba8.af").left(48));
  damaged << write_bytes(in_root("cut.avif"), fixture_bytes("avif", "frames.avif").left(48));
  damaged << write_bytes(in_root("cut.jxl"), fixture_bytes("jxl", "conformance-patches-lossless.jxl").left(24));
  damaged << write_bytes(in_root("cut.dds"), fixture_bytes("dds", "pillow-dxt5-16x16.dds").left(60));
  damaged << write_bytes(in_root("garbage.kra"), QByteArray(3000, 'k'));
  damaged << write_bytes(in_root("garbage.exr"), QByteArray(3000, 'e'));
  damaged << write_bytes(in_root("garbage.nef"), QByteArray(3000, 'n'));
  damaged << write_bytes(in_root("garbage.psd"), QByteArray("8BPS") + QByteArray(3000, 'p'));
  damaged << write_bytes(in_root("garbage.tif"), QByteArray("II*\0", 4) + QByteArray(3000, 't'));
  damaged << write_bytes(in_root("garbage.svg"), QByteArray("not an SVG at all"));
  damaged << write_bytes(in_root("cut.svgz"), gzip_bytes(QByteArray(kSvgText)).left(40));
  damaged << write_bytes(in_root("garbage.pdf"), QByteArray("%PDF-1.4\n") + QByteArray(3000, 'x'));
  // A PDF that opens only with a password: no picture and no question.
  damaged << write_bytes(in_root("password.pdf"), encrypted_aesv2_pdf_bytes());
  // An SVG that places an outside image file (here on a server, which nothing may reach unasked),
  // and one whose entity definitions could hide such a reference.
  damaged << write_bytes(in_root("outside-image.svg"),
                         QByteArray("<svg xmlns=\"http://www.w3.org/2000/svg\" xmlns:xlink=\"http://www.w3.org/1999/xlink\" "
                                    "width=\"40\" height=\"20\"><rect width=\"40\" height=\"20\" fill=\"red\"/>"
                                    "<image width=\"10\" height=\"10\" "
                                    "xlink:href=\"//patchy-test-host.invalid/share/picture.png\"/></svg>"));
  damaged << write_bytes(in_root("entities.svg"),
                         QByteArray("<!DOCTYPE svg [<!ENTITY e \"x\">]><svg xmlns=\"http://www.w3.org/2000/svg\" "
                                    "width=\"40\" height=\"20\"><rect width=\"40\" height=\"20\" fill=\"red\"/></svg>"));

  {
    RecentThumbnailCache cache;
    for (const auto& path : damaged) {
      if (settled_state(cache, path) != RecentThumbnailState::unavailable) {
        std::cerr << "a picture was made for " << path.toStdString() << std::endl;
        CHECK(false);
      }
      CHECK(cache.image(path) == nullptr);
    }
    CHECK(wait_until_idle(cache));
    CHECK(QApplication::activeModalWidget() == nullptr);
  }
  // Each has its marker and no picture; nothing else is in the folder.
  for (const auto& path : damaged) {
    if (!QFileInfo::exists(marker_file(path))) {
      std::cerr << "no marker for " << path.toStdString() << std::endl;
      CHECK(false);
    }
    CHECK(!QFileInfo::exists(patchy::ui::recent_thumbnail_cache_file(path)));
  }
  CHECK(QDir(cache_dir).entryList(QDir::Files).size() == damaged.size());

  // The next start: the markers answer, and no file is opened or read again.
  {
    const int opens = patchy::ui::recent_thumbnail_file_opens_for_testing();
    const int reads = patchy::ui::recent_thumbnail_document_reads_for_testing();
    RecentThumbnailCache cache;
    for (const auto& path : damaged) {
      CHECK(settled_state(cache, path) == RecentThumbnailState::unavailable);
    }
    CHECK(wait_until_idle(cache));
    CHECK(patchy::ui::recent_thumbnail_file_opens_for_testing() == opens);
    CHECK(patchy::ui::recent_thumbnail_document_reads_for_testing() == reads);

    // A file that changed is looked at again: this one is whole now and gets its picture,
    // and its marker goes.
    const auto repaired = damaged[0];
    write_bytes(repaired, fixture_bytes("xcf", "groups.xcf"));
    RecentThumbnailCache next;
    stored_picture(next, repaired, reader_canvas(repaired, "xcf"));
    CHECK(patchy::ui::recent_thumbnail_document_reads_for_testing() == reads + 1);

    // Removing an entry deletes its marker; the sweep deletes the markers no entry owns;
    // clear (a quit in list view) deletes the rest. Never anything that is not the cache's.
    const auto foreign = cache_dir + QStringLiteral("/notes.none");
    write_bytes(foreign, QByteArray("mine"));
    next.forget({damaged[1]});
    CHECK(wait_until_idle(next));
    CHECK(!QFileInfo::exists(marker_file(damaged[1])));
    CHECK(QFileInfo::exists(marker_file(damaged[2])));
    next.retain_only({damaged[2], damaged[3], repaired});
    CHECK(wait_until_idle(next));
    CHECK(QFileInfo::exists(marker_file(damaged[2])) && QFileInfo::exists(marker_file(damaged[3])));
    CHECK(!QFileInfo::exists(marker_file(damaged[4])));
    CHECK(QFileInfo::exists(patchy::ui::recent_thumbnail_cache_file(repaired)));
    next.clear();
    CHECK(wait_until_idle(next));
    CHECK(QDir(cache_dir).entryList(QDir::Files) == QStringList{QStringLiteral("notes.none")});
    for (const auto& path : damaged) {
      CHECK(QFileInfo::exists(path));  // the user's files are never touched
    }
  }
}

void ui_recent_thumbnails_caps_refuse_a_file_before_it_is_decoded() {
  using namespace patchy::test::ui;
  const auto cache_dir = fresh_cache_dir(QStringLiteral("caps-cache"));
  EnvironmentGuard cache_guard("PATCHY_RECENT_THUMBNAILS_DIR", cache_dir);
  const auto root = scratch_file(QStringLiteral("caps"));
  CHECK(QDir().mkpath(root));
  const auto in_root = [&](const char* name) { return root + QLatin1Char('/') + QString::fromLatin1(name); };
  const auto grown = [&](const char* name, qint64 bytes) {
    const auto path = in_root(name);
    QFile file(path);
    CHECK(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    CHECK(file.resize(bytes));
    return path;
  };

  // The XCF reader's limits, as the worker sets them: refused from the header and the layer
  // sizes, before a tile is decoded; untouched reads are as before.
  const auto xcf_bytes = to_vector(read_bytes(
      patchy::ui::to_qstring(patchy::test::committed_format_fixture_path("xcf", "groups.xcf"))));
  const auto xcf_canvas = patchy::xcf::DocumentIo::read(xcf_bytes);
  const auto canvas_pixels = static_cast<std::uint64_t>(xcf_canvas.width()) * static_cast<std::uint64_t>(xcf_canvas.height());
  const auto refused = [&](patchy::xcf::ReadLimits limits) {
    const patchy::xcf::ScopedReadLimits scope(limits);
    try {
      (void)patchy::xcf::DocumentIo::read(xcf_bytes);
    } catch (const std::exception&) {
      return true;
    }
    return false;
  };
  CHECK(refused({canvas_pixels - 1, 0, true}));
  CHECK(!refused({canvas_pixels, 0, true}));
  CHECK(refused({0, 16, true}));
  CHECK(!refused({0, canvas_pixels * 4 * 64, false}));
  CHECK(!refused({}));
  (void)patchy::xcf::DocumentIo::read(xcf_bytes);  // the limits ended with their scope

  // Files past the byte caps are never opened: only their size is looked at.
  QStringList over;
  over << grown("large.xcf", patchy::ui::kRecentThumbnailMaxDocumentBytes + 1);
  over << grown("large.jxl", patchy::ui::kRecentThumbnailMaxDocumentBytes + 1);
  over << grown("large.svg", patchy::ui::kRecentThumbnailMaxSvgBytes + 1);
  {
    const int opens = patchy::ui::recent_thumbnail_file_opens_for_testing();
    const int reads = patchy::ui::recent_thumbnail_document_reads_for_testing();
    RecentThumbnailCache cache;
    for (const auto& path : over) {
      CHECK(settled_state(cache, path) == RecentThumbnailState::unavailable);
    }
    CHECK(wait_until_idle(cache));
    CHECK(patchy::ui::recent_thumbnail_file_opens_for_testing() == opens);
    CHECK(patchy::ui::recent_thumbnail_document_reads_for_testing() == reads);
  }
  for (const auto& path : over) {
    CHECK(QFileInfo::exists(marker_file(path)));
    CHECK(QFile::remove(path));
  }

  // A canvas past the pixel cap, told from the header: an XCF and a PSD of 9000 x 9000 whose
  // pixel data is not even there.
  QByteArray xcf_header("gimp xcf v011\0", 14);
  put_u32(xcf_header, 9000);
  put_u32(xcf_header, 9000);
  put_u32(xcf_header, 0);    // RGB
  put_u32(xcf_header, 150);  // 8-bit perceptual
  xcf_header.append(QByteArray(64, '\0'));  // no properties, no layers, no channels
  QByteArray psd_header("8BPS");
  put_u16(psd_header, 1);
  psd_header.append(QByteArray(6, '\0'));
  put_u16(psd_header, 3);
  put_u32(psd_header, 9000);
  put_u32(psd_header, 9000);
  put_u16(psd_header, 8);
  put_u16(psd_header, 3);
  psd_header.append(QByteArray(64, '\0'));  // empty color mode, resource and layer sections
  RecentThumbnailCache cache;
  for (const auto& path : {write_bytes(in_root("wide.xcf"), xcf_header), write_bytes(in_root("wide.psd"), psd_header)}) {
    CHECK(settled_state(cache, path) == RecentThumbnailState::unavailable);
    CHECK(wait_until_idle(cache));
    CHECK(QFileInfo::exists(marker_file(path)));
  }
}

void ui_recent_thumbnails_quick_pictures_come_before_slow_ones() {
  using namespace patchy::test::ui;
  const auto cache_dir = fresh_cache_dir(QStringLiteral("order-cache"));
  EnvironmentGuard cache_guard("PATCHY_RECENT_THUMBNAILS_DIR", cache_dir);
  const auto root = scratch_file(QStringLiteral("order"));
  CHECK(QDir().mkpath(root));
  const auto in_root = [&](const char* name) { return root + QLatin1Char('/') + QString::fromLatin1(name); };

  const auto slow_a = copy_fixture("xcf", "groups.xcf", in_root("a.xcf"));
  const auto slow_b = copy_fixture("xcf", "modes.xcf", in_root("b.xcf"));
  const auto quick_a = write_png(in_root("a.png"), QColor(10, 200, 10));
  const auto quick_b = write_png(in_root("b.png"), QColor(10, 10, 200));
  const auto removed = copy_fixture("xcf", "plain-rgba.xcf", in_root("removed.xcf"));

  RecentThumbnailCache cache;
  QStringList answered;
  QObject::connect(&cache, &RecentThumbnailCache::thumbnail_changed, &cache,
                   [&answered](const QString& path) { answered << QFileInfo(path).fileName(); });
  // Asked for in the order a grid paints them: the two layered files first. The loads of a
  // first paint go to the worker together, so the worker's own order is what answers.
  cache.request(slow_a);
  cache.request(removed);
  cache.request(slow_b);
  cache.request(quick_a);
  cache.request(quick_b);
  // An entry removed while its file waits for the slow pass: its picture is never made.
  cache.forget({removed});
  CHECK(wait_until_idle(cache));
  CHECK(process_events_until([&] { return answered.size() >= 4; }, 8000));
  CHECK(answered == QStringList({QStringLiteral("a.png"), QStringLiteral("b.png"), QStringLiteral("a.xcf"),
                                 QStringLiteral("b.xcf")}));
  for (const auto& path : {slow_a, slow_b, quick_a, quick_b}) {
    CHECK(cache.state(path) == RecentThumbnailState::ready);
  }
  CHECK(cache.loads_in_flight() == 0);
  CHECK(!QFileInfo::exists(patchy::ui::recent_thumbnail_cache_file(removed)));
  CHECK(!QFileInfo::exists(marker_file(removed)));
}

void ui_recent_thumbnails_new_kinds_read_unicode_paths() {
  using namespace patchy::test::ui;
  const auto root =
      QFileInfo(patchy::ui::to_qstring(patchy::test::unicode_artifact_dir(u8"recent-thumbnail-kinds"))).absoluteFilePath();
  const auto cache_dir = root + QStringLiteral("/") + q(patchy::test::kUnicodeDirName) + QStringLiteral(" cache");
  EnvironmentGuard cache_guard("PATCHY_RECENT_THUMBNAILS_DIR", cache_dir);
  const auto named = [&](const char* extension) {
    return root + QLatin1Char('/') + q(patchy::test::kUnicodeCombinedStem) + QLatin1Char('.') +
           QString::fromLatin1(extension);
  };

  RecentThumbnailCache cache;
  // Every way a file is opened for its picture: a reader's whole-file read (XCF), the PSD
  // front read, the zip preview (OpenRaster, Krita), the header read (Paint.NET), the SVG
  // read, and Qt PDF's own load.
  const auto xcf = copy_fixture("xcf", "groups.xcf", named("xcf"));
  stored_picture(cache, xcf, reader_canvas(xcf, "xcf"));
  CHECK(near_color(center_color(stored_picture(cache, write_psd_with_thumbnail(named("psd"), QColor(20, 150, 170)), QSize())),
                   QColor(20, 150, 170), 20));
  const auto ora = copy_fixture("ora", "python-layers.ora", named("ora"));
  stored_picture(cache, ora, reader_canvas(ora, "ora"));
  const auto kra = write_container(named("kra"), "application/x-krita",
                                   {{"mergedimage.png", to_vector(png_bytes(QColor(40, 190, 70), QSize(300, 100))), true}});
  stored_picture(cache, kra, QSize(300, 100));
  const auto pdn = copy_fixture("pdn", "blend-modes.pdn", named("pdn"));
  stored_picture(cache, pdn, reader_canvas(pdn, "pdn"));
  stored_picture(cache, write_bytes(named("svg"), QByteArray(kSvgText)), QSize(40, 20));
#ifdef PATCHY_HAVE_QT_PDF
  stored_picture(cache, write_pdf(named("pdf"), {QColor(210, 40, 40), QColor(40, 40, 210)}), QSize(400, 200));
#endif
  // Qt's reader, on the file the worker opens for it (a JPEG decodes reduced).
  CHECK(near_color(center_color(stored_picture(cache, write_bytes(named("jpg"), jpeg_bytes(QColor(40, 110, 200), QSize(900, 300))),
                                               QSize(900, 300))),
                   QColor(40, 110, 200)));
}

// --- GitHub issue 759 and the second follow-up of 750 -------------------------------------------

// A little-endian TIFF of one JPEG-compressed strip (compression 7), which Qt's bundled libtiff
// cannot decode. `claimed` is the size its directory gives; the strip is `jpeg` as it stands.
QByteArray jpeg_tiff_bytes(const QByteArray& jpeg, QSize claimed) {
  QByteArray tiff("II", 2);
  const auto put16 = [&tiff](unsigned value) {
    tiff.append(static_cast<char>(value & 0xFFU));
    tiff.append(static_cast<char>((value >> 8U) & 0xFFU));
  };
  const auto put32 = [&put16](unsigned value) {
    put16(value & 0xFFFFU);
    put16(value >> 16U);
  };
  constexpr unsigned kEntries = 10;
  constexpr unsigned kBitsAt = 8 + 2 + kEntries * 12 + 4;
  constexpr unsigned kStripAt = kBitsAt + 6;
  put16(42);
  put32(8);
  put16(kEntries);
  const auto entry = [&](unsigned tag, unsigned type, unsigned count, unsigned value) {
    put16(tag);
    put16(type);
    put32(count);
    put32(value);  // a lone 16-bit value sits in the low half, which little-endian puts first
  };
  entry(256, 4, 1, static_cast<unsigned>(claimed.width()));
  entry(257, 4, 1, static_cast<unsigned>(claimed.height()));
  entry(258, 3, 3, kBitsAt);
  entry(259, 3, 1, 7);
  entry(262, 3, 1, 6);
  entry(273, 4, 1, kStripAt);
  entry(277, 3, 1, 3);
  entry(278, 4, 1, static_cast<unsigned>(claimed.height()));
  entry(279, 4, 1, static_cast<unsigned>(jpeg.size()));
  entry(284, 3, 1, 1);
  put32(0);
  put16(8);
  put16(8);
  put16(8);
  tiff.append(jpeg);
  return tiff;
}

// `jpeg` with the size in its frame header replaced; its data stays what it was.
QByteArray with_frame_size(QByteArray jpeg, int width, int height) {
  qsizetype at = 2;
  while (at + 9 < jpeg.size()) {
    const auto marker = static_cast<unsigned char>(jpeg[at + 1]);
    if (marker >= 0xc0 && marker <= 0xcf && marker != 0xc4 && marker != 0xc8 && marker != 0xcc) {
      jpeg[at + 5] = static_cast<char>(height >> 8);
      jpeg[at + 6] = static_cast<char>(height);
      jpeg[at + 7] = static_cast<char>(width >> 8);
      jpeg[at + 8] = static_cast<char>(width);
      return jpeg;
    }
    at += 2 + ((static_cast<unsigned char>(jpeg[at + 2]) << 8) | static_cast<unsigned char>(jpeg[at + 3]));
  }
  CHECK(false);
  return jpeg;
}

// The marker an earlier build left beside a file it could not picture.
void write_old_marker(const QString& path, int version = 1) {
  const QFileInfo info(path);
  CHECK(QDir().mkpath(QFileInfo(marker_file(path)).absolutePath()));
  write_bytes(marker_file(path), QByteArray("PatchyNoThumbnail ") + QByteArray::number(version) + '\n' +
                                     QByteArray::number(info.size()) + '\n' +
                                     QByteArray::number(info.lastModified().toMSecsSinceEpoch()) + '\n');
}

// A cache file as this build writes them (text key version 2), holding `image`.
void write_cache_picture(const QString& path, const QImage& image) {
  const QFileInfo info(path);
  auto stamped = image;
  stamped.setText(QStringLiteral("PatchyThumbnail"), QStringLiteral("2"));
  stamped.setText(QStringLiteral("PatchySourceSize"), QString::number(info.size()));
  stamped.setText(QStringLiteral("PatchySourceModified"), QString::number(info.lastModified().toMSecsSinceEpoch()));
  const auto file = patchy::ui::recent_thumbnail_cache_file(path);
  CHECK(QDir().mkpath(QFileInfo(file).absolutePath()));
  CHECK(stamped.save(file, "PNG"));
}

QSize stored_size(const QString& path) {
  QImage stored;
  return stored.load(patchy::ui::recent_thumbnail_cache_file(path), "PNG") ? stored.size() : QSize();
}

// The grid pictures the TIFFs and JPEGs Qt's readers refuse, through the decoders a file is
// opened with, and looks again at the ones an earlier build gave up on.
void ui_recent_thumbnails_picture_jpeg_tiffs_and_deep_jpegs() {
  using namespace patchy::test::ui;
  const auto root = QFileInfo(patchy::ui::to_qstring(patchy::test::unicode_artifact_dir(u8"recent-thumbnail-jpegs")))
                        .absoluteFilePath();
  EnvironmentGuard cache_guard("PATCHY_RECENT_THUMBNAILS_DIR", fresh_cache_dir(QStringLiteral("jpeg-kinds-cache")));
  const auto named = [&](const char* suffix) {
    return root + QLatin1Char('/') + q(patchy::test::kUnicodeCombinedStem) + QString::fromLatin1(suffix);
  };
  const QColor color(40, 110, 200);
  const auto tiff = write_bytes(named("1.tif"), jpeg_tiff_bytes(jpeg_bytes(color, QSize(96, 48)), QSize(96, 48)));
  const auto twelve_bit = copy_fixture("jpeg", "testorig12.jpg", named("2.jpg"));
  const auto lossless = copy_fixture("jpeg", "lossless16-rgb.jpg", named("3.jpg"));
  const auto lossless_gray = copy_fixture("jpeg", "lossless12-gray.jpg", named("4.jpg"));
  for (const auto& path : {tiff, twelve_bit, lossless, lossless_gray}) {
    write_old_marker(path);
  }

  RecentThumbnailCache cache;
  // stored_picture also checks that the marker is gone.
  CHECK(near_color(center_color(stored_picture(cache, tiff, QSize(96, 48))), color));
  for (const auto& path : {twelve_bit, lossless, lossless_gray}) {
    const auto decoded = patchy::jpeg_deep::read_deep_jpeg(to_vector(read_bytes(path)));
    stored_picture(cache, path, QSize(decoded.width, decoded.height));
  }

  // Past the worker's pixel cap, told from the headers: a TIFF that says so, one whose strip
  // does, and a 12-bit JPEG. None is decoded; each has a marker and no picture.
  const auto small_jpeg = jpeg_bytes(color, QSize(96, 48));
  const auto refused_jpeg = write_bytes(
      named("5.jpg"),
      with_frame_size(read_bytes(patchy::ui::to_qstring(
                          patchy::test::committed_format_fixture_path("jpeg", "testorig12.jpg"))),
                      9000, 9000));
  for (const auto& path :
       {write_bytes(named("6.tif"), jpeg_tiff_bytes(small_jpeg, QSize(9000, 9000))),
        write_bytes(named("7.tif"),
                    jpeg_tiff_bytes(with_frame_size(small_jpeg, 9000, 9000), QSize(96, 48))),
        refused_jpeg, write_bytes(named("8.jpg"), read_bytes(twelve_bit).left(200))}) {
    if (settled_state(cache, path) != RecentThumbnailState::unavailable) {
      std::cerr << "a picture was made for " << path.toStdString() << std::endl;
      CHECK(false);
    }
    CHECK(wait_until_idle(cache));
    CHECK(QFileInfo::exists(marker_file(path)));
  }
}

// Keeps a file from being opened for as long as it lives: held with no sharing, as a program
// that has the file to itself holds it on Windows, and with its permissions taken away
// elsewhere. The file can still be stat'ed, so the grid sees it is there.
class UnopenableFile {
 public:
  explicit UnopenableFile(const QString& path) : path_(path) {
#ifdef Q_OS_WIN
    const auto native = QDir::toNativeSeparators(path);
    if (_wsopen_s(&descriptor_, reinterpret_cast<const wchar_t*>(native.utf16()), _O_RDONLY | _O_BINARY, _SH_DENYRW,
                  _S_IREAD) != 0) {
      descriptor_ = -1;
    }
#else
    permissions_ = QFile::permissions(path);
    QFile::setPermissions(path, QFileDevice::Permissions());
#endif
  }
  ~UnopenableFile() {
#ifdef Q_OS_WIN
    if (descriptor_ >= 0) {
      _close(descriptor_);
    }
#else
    QFile::setPermissions(path_, permissions_);
#endif
  }
  UnopenableFile(const UnopenableFile&) = delete;
  UnopenableFile& operator=(const UnopenableFile&) = delete;

  // False where nothing stops this process from opening the file (a run as root).
  [[nodiscard]] bool held() const {
    QFile probe(path_);
    return !probe.open(QIODevice::ReadOnly);
  }

 private:
  QString path_;
#ifdef Q_OS_WIN
  int descriptor_{-1};
#else
  QFileDevice::Permissions permissions_;
#endif
};

// A file that does not open at the moment the grid looks (another program holds it) is no
// file without a picture: it gets no marker, and its picture is made at the next look. A JPEG,
// a PNG, an SVG and a PDF took a marker for that, and then kept no picture for as long as the
// file stayed the same. The JPEG has the name of the report: a trade mark sign in the middle.
void ui_recent_thumbnails_file_that_does_not_open_gets_no_marker() {
  using namespace patchy::test::ui;
  const auto root = QFileInfo(patchy::ui::to_qstring(patchy::test::unicode_artifact_dir(u8"recent-thumbnail-locked")))
                        .absoluteFilePath();
  const auto cache_dir = fresh_cache_dir(QStringLiteral("locked-cache"));
  EnvironmentGuard cache_guard("PATCHY_RECENT_THUMBNAILS_DIR", cache_dir);
  const auto named = [&](const char* extension) {
    return root + QLatin1Char('/') + q(u8"Bloodborne\u2122_20150411193815.") + QString::fromLatin1(extension);
  };
  const QColor color(40, 110, 200);
  struct File {
    QString path;
    QSize canvas;
  };
  std::vector<File> files;
  files.push_back({write_bytes(named("jpg"), jpeg_bytes(color, QSize(600, 300))), QSize(600, 300)});
  files.push_back({write_png(named("png"), color, QSize(600, 300)), QSize(600, 300)});
  files.push_back({write_bytes(named("svg"), QByteArray(kSvgText)), QSize(40, 20)});
#ifdef PATCHY_HAVE_QT_PDF
  files.push_back({write_pdf(named("pdf"), {color}), QSize(400, 200)});
#endif

  RecentThumbnailCache cache;
  {
    std::vector<std::unique_ptr<UnopenableFile>> holds;
    bool all_held = true;
    for (const auto& file : files) {
      holds.push_back(std::make_unique<UnopenableFile>(file.path));
      all_held = all_held && holds.back()->held();
    }
    if (all_held) {
      for (const auto& file : files) {
        if (settled_state(cache, file.path) != RecentThumbnailState::unavailable) {
          std::cerr << "a picture was made for " << file.path.toStdString() << std::endl;
          CHECK(false);
        }
        CHECK(cache.image(file.path) == nullptr);
        CHECK(cache.reason(file.path) == RecentThumbnailReason::unreadable);
      }
      CHECK(wait_until_idle(cache));
      // Neither a picture nor a marker: the folder holds nothing, if it was made at all.
      CHECK(!QFileInfo::exists(cache_dir) || QDir(cache_dir).entryList(QDir::Files).isEmpty());
    }
  }
  // The files open again and the Home Screen is shown again (a document was closed, or Patchy
  // started): each gets another look, and its picture.
  cache.refresh_all();
  for (const auto& file : files) {
    const auto stored = stored_picture(cache, file.path, file.canvas);
    if (file.canvas == QSize(600, 300)) {
      CHECK(near_color(center_color(stored), color));
    }
  }

  // What an earlier build left for such a file: its marker (version 2), which no longer counts.
  cache.clear();
  CHECK(wait_until_idle(cache));
  CHECK(QDir(cache_dir).entryList(QDir::Files).isEmpty());
  for (const auto& file : files) {
    write_old_marker(file.path, 2);
  }
  RecentThumbnailCache next_start;
  for (const auto& file : files) {
    stored_picture(next_start, file.path, file.canvas);  // also checks that the marker is gone
  }
}

// --- Files on network locations, read in the background -----------------------------------------

// Sends the files of `folders` the network files' way for a scope (each folder a server of its
// own), with short times, and puts the real rules back.
struct NetworkTestHooks {
  NetworkTestHooks(const QStringList& folders, int probe_wait_ms, int backoff_ms, int recheck_ms) {
    patchy::ui::set_recent_thumbnail_network_roots_for_testing(folders);
    patchy::ui::set_recent_thumbnail_network_timing_for_testing(probe_wait_ms, backoff_ms, recheck_ms);
  }
  ~NetworkTestHooks() {
    patchy::ui::set_network_probe_for_testing({});
    patchy::ui::set_recent_thumbnail_network_roots_for_testing({});
    patchy::ui::set_recent_thumbnail_network_timing_for_testing(0, 0, 0);
  }
  NetworkTestHooks(const NetworkTestHooks&) = delete;
  NetworkTestHooks& operator=(const NetworkTestHooks&) = delete;
};

// What the reachability check's thread does in a test: answers, or hangs like a stat on a
// server that is gone. Shared with that thread, which may still be waiting when the test ends.
struct ProbeScript {
  std::mutex mutex;
  std::condition_variable released;
  bool hang{false};
  bool release{false};
  std::atomic<int> calls{0};
};

std::shared_ptr<ProbeScript> install_probe_script() {
  auto script = std::make_shared<ProbeScript>();
  patchy::ui::set_network_probe_for_testing([script](const std::filesystem::path&) {
    ++script->calls;
    std::unique_lock<std::mutex> lock(script->mutex);
    if (script->hang) {
      script->released.wait(lock, [&script] { return script->release; });
      return patchy::ui::NetworkProbeAnswer::unreachable;
    }
    return patchy::ui::NetworkProbeAnswer::reachable;
  });
  return script;
}

// The cache file of `path` filled with one color, its text keys kept: the "stored picture".
void repaint_cache_file(const QString& path, QColor color) {
  const auto cache_file = patchy::ui::recent_thumbnail_cache_file(path);
  QImage stored;
  CHECK(stored.load(cache_file, "PNG"));
  QImage repainted = stored.copy();
  repainted.fill(color);
  for (const auto& key : stored.textKeys()) {
    repainted.setText(key, stored.text(key));
  }
  CHECK(repainted.save(cache_file, "PNG"));
}

// A recent file on a network location gets its picture by itself: the network worker checks
// that the server answers, once, and then looks at the file like a local one, within smaller
// size limits. A stored picture is shown as long as the file is the one it was made from.
// With Preferences off nothing is asked of the server and nothing read.
void ui_recent_thumbnails_network_files_are_pictured_in_the_background() {
  using namespace patchy::test::ui;
  const auto share = QDir::cleanPath(scratch_file(QStringLiteral("network-share")));
  if (QFileInfo::exists(share)) {
    CHECK(remove_test_scratch_dir(share));
  }
  CHECK(QDir().mkpath(share));
  EnvironmentGuard cache_guard("PATCHY_RECENT_THUMBNAILS_DIR", fresh_cache_dir(QStringLiteral("network-read-cache")));
  NetworkTestHooks hooks({share}, 2000, 60000, 60000);
  const auto script = install_probe_script();
  const auto in_share = [&](const QString& name) { return share + QLatin1Char('/') + name; };
  const QColor color(40, 110, 200);
  const QColor other(200, 60, 40);
  const auto jpeg = write_bytes(in_share(q(u8"Bloodborne\u2122_20150411193815.jpg")), jpeg_bytes(color, QSize(600, 300)));
  const auto png = write_png(in_share(QStringLiteral("picture.png")), color, QSize(600, 300));
  const auto garbage = write_bytes(in_share(QStringLiteral("garbage.png")), QByteArray(4096, 'x'));

  {
    RecentThumbnailCache cache;
    CHECK(cache.network_reads_enabled());  // the default
    CHECK(near_color(center_color(stored_picture(cache, jpeg, QSize(600, 300))), color));
    CHECK(near_color(center_color(stored_picture(cache, png, QSize(600, 300))), color));
#ifdef PATCHY_HAVE_QT_PDF
    // A kind the slow pass makes: it waits behind the network worker's quick looks only.
    stored_picture(cache, write_pdf(in_share(QStringLiteral("pages.pdf")), {color}), QSize(400, 200));
#endif
    // A file that has no picture gets its marker, as a local one does: its server answered.
    CHECK(settled_state(cache, garbage) == RecentThumbnailState::unavailable);
    CHECK(wait_until_idle(cache));
    CHECK(cache.reason(garbage) == RecentThumbnailReason::no_picture);
    CHECK(QFileInfo::exists(marker_file(garbage)));
    // One check stood for the server, however many of its files were looked at.
    CHECK(script->calls.load() == 1);
  }

  // The next start. A stored picture is shown as it is while its file is the same (the cache
  // file is repainted here, and that is what comes back); a file that changed is pictured again.
  repaint_cache_file(jpeg, QColor(255, 255, 255));
  write_png(png, other, QSize(640, 320));
  {
    RecentThumbnailCache cache;
    CHECK(settled_state(cache, jpeg) == RecentThumbnailState::ready);
    CHECK(near_color(center_color(*cache.image(jpeg)), QColor(255, 255, 255)));
    CHECK(near_color(center_color(stored_picture(cache, png, QSize(640, 320))), other));
    CHECK(wait_until_idle(cache));
  }

  // Preferences off: the server is not asked and no file is opened. A stored picture still
  // shows, and a file without one says it is on a network location.
  {
    const int calls = script->calls.load();
    const int opens = patchy::ui::recent_thumbnail_file_opens_for_testing();
    const auto unseen = write_png(in_share(QStringLiteral("unseen.png")), other, QSize(600, 300));
    RecentThumbnailCache cache;
    cache.set_network_reads_enabled(false);
    CHECK(settled_state(cache, unseen) == RecentThumbnailState::unavailable);
    CHECK(cache.reason(unseen) == RecentThumbnailReason::network);
    CHECK(settled_state(cache, png) == RecentThumbnailState::ready);
    CHECK(near_color(center_color(*cache.image(png)), other));
    CHECK(wait_until_idle(cache));
    CHECK(script->calls.load() == calls);
    CHECK(patchy::ui::recent_thumbnail_file_opens_for_testing() == opens);
    CHECK(!QFileInfo::exists(patchy::ui::recent_thumbnail_cache_file(unseen)));
    CHECK(!QFileInfo::exists(marker_file(unseen)));
  }

  // A file past the network limit is not opened over the link. The same file is pictured once
  // it counts as local.
  const auto large = write_bytes(in_share(QStringLiteral("large.jpg")), jpeg_bytes(color, QSize(600, 300)));
  {
    QFile file(large);
    CHECK(file.resize(patchy::ui::kRecentThumbnailMaxNetworkSourceBytes + 1));
  }
  {
    const int opens = patchy::ui::recent_thumbnail_file_opens_for_testing();
    RecentThumbnailCache cache;
    CHECK(settled_state(cache, large) == RecentThumbnailState::unavailable);
    CHECK(wait_until_idle(cache));
    CHECK(cache.reason(large) == RecentThumbnailReason::no_picture);
    CHECK(patchy::ui::recent_thumbnail_file_opens_for_testing() == opens);
    cache.forget({large});  // its marker goes with the entry
    CHECK(wait_until_idle(cache));
  }
  patchy::ui::set_recent_thumbnail_network_roots_for_testing({});
  {
    RecentThumbnailCache cache;
    CHECK(near_color(center_color(stored_picture(cache, large, QSize(600, 300))), color));
  }
  QFile::remove(large);
}

// A server that does not answer holds nothing up. Its check waits on a thread of its own, for
// a bounded time; meanwhile local pictures are made, and afterwards its files are skipped for
// the back-off time without another check. They get no marker, a stored picture stays shown,
// and nothing the cache or a quit waits for is left running. When the server is back, its
// files are pictured.
void ui_recent_thumbnails_unreachable_network_server_holds_nothing_up() {
  using namespace patchy::test::ui;
  const auto share = QDir::cleanPath(scratch_file(QStringLiteral("network-gone")));
  if (QFileInfo::exists(share)) {
    CHECK(remove_test_scratch_dir(share));
  }
  CHECK(QDir().mkpath(share));
  EnvironmentGuard cache_guard("PATCHY_RECENT_THUMBNAILS_DIR", fresh_cache_dir(QStringLiteral("network-gone-cache")));
  constexpr int kProbeWaitMs = 1500;
  constexpr int kBackoffMs = 700;
  NetworkTestHooks hooks({share}, kProbeWaitMs, kBackoffMs, 60000);
  const auto script = install_probe_script();
  {
    const std::lock_guard<std::mutex> lock(script->mutex);
    script->hang = true;  // the stat never comes back, as on a server that is gone
  }
  const auto in_share = [&](const char* name) { return share + QLatin1Char('/') + QString::fromLatin1(name); };
  const QColor color(40, 110, 200);
  const auto first = write_png(in_share("first.png"), color, QSize(600, 300));
  const auto second = write_png(in_share("second.png"), color, QSize(600, 300));
  const auto kept = write_png(in_share("kept.png"), color, QSize(600, 300));
  QImage stored_before(512, 256, QImage::Format_RGB32);
  stored_before.fill(QColor(255, 255, 255));
  write_cache_picture(kept, stored_before);
  const auto local = write_png(scratch_file(QStringLiteral("network-gone-local.png")), QColor(50, 170, 70), QSize(600, 300));
  QFile::remove(patchy::ui::recent_thumbnail_cache_file(local));
  const int workers_before = patchy::ui::tracked_background_worker_count();

  RecentThumbnailCache cache;
  cache.request(first);
  cache.request(second);
  cache.request(kept);
  // The local picture arrives while the server's check is still waiting.
  CHECK(settled_state(cache, local) == RecentThumbnailState::ready);
  CHECK(cache.state(first) == RecentThumbnailState::pending);
  CHECK(script->calls.load() <= 1);
  // The stored picture of a file on that server shows at once, before any answer.
  CHECK(process_events_until([&] { return cache.image(kept) != nullptr; }, 1000));
  CHECK(cache.state(kept) == RecentThumbnailState::pending);
  CHECK(near_color(center_color(*cache.image(kept)), QColor(255, 255, 255)));

  // The wait runs out: the server's files are answered, one check for all of them.
  for (const auto& path : {first, second}) {
    CHECK(settled_state(cache, path) == RecentThumbnailState::unavailable);
    CHECK(cache.reason(path) == RecentThumbnailReason::server_unreachable);
    CHECK(!cache.reason_text(path).isEmpty());
    CHECK(!QFileInfo::exists(marker_file(path)));
    CHECK(!QFileInfo::exists(patchy::ui::recent_thumbnail_cache_file(path)));
  }
  CHECK(settled_state(cache, kept) == RecentThumbnailState::ready);
  CHECK(near_color(center_color(*cache.image(kept)), QColor(255, 255, 255)));
  CHECK(wait_until_idle(cache));
  CHECK(script->calls.load() == 1);
  // The check's own thread is still waiting for its server. Nothing waits for it: the cache is
  // idle, and so is everything a quit waits for.
  CHECK(!cache.busy());
  CHECK(patchy::ui::tracked_background_worker_count() == workers_before);
  CHECK(patchy::ui::wait_for_tracked_background_workers(std::chrono::milliseconds(2000)));

  // The server is back, and its back-off time has passed: the next look pictures its files.
  {
    const std::lock_guard<std::mutex> lock(script->mutex);
    script->hang = false;
    script->release = true;
  }
  script->released.notify_all();
  process_events_for(kBackoffMs + 300);
  cache.refresh_all();
  for (const auto& path : {first, second}) {
    CHECK(near_color(center_color(stored_picture(cache, path, QSize(600, 300))), color));
  }
  CHECK(script->calls.load() == 2);
}

// The checkbox in Preferences > Application is on by default, stores the choice and tells the
// Home Screen's cache at once.
void ui_preferences_network_home_screen_thumbnails_saves_the_choice() {
  using namespace patchy::test::ui;
  using patchy::test::ui::app_shell_support::run_preferences_dialog;
  const auto key = QStringLiteral("startPanel/networkThumbnails");
  SettingsValueRestorer restorer(key);
  {
    auto store = patchy::ui::app_settings();
    store.remove(key);
    store.sync();
  }
  CHECK(patchy::ui::stored_start_panel_network_thumbnails());  // a new profile: on
  const auto find_check = [](QDialog& dialog) {
    return dialog.findChild<QCheckBox*>(QStringLiteral("preferencesNetworkRecentThumbnailsCheck"));
  };
  MainWindow window;
  show_window(window);
  auto& thumbnails = panel_parts(window).panel->recent_thumbnails();
  CHECK(thumbnails.network_reads_enabled());
  run_preferences_dialog(window, /*accept=*/true, [&](QDialog& dialog) {
    auto* check = find_check(dialog);
    CHECK(check != nullptr);
    if (check == nullptr) {
      return;
    }
    CHECK(check->isChecked());
    CHECK(check->text() == QStringLiteral("Make Home Screen thumbnails for files on network locations"));
    CHECK(check->toolTip().contains(QStringLiteral("network locations")));
    // Visual record: the row in the Application page.
    CHECK(select_preferences_page(dialog, QStringLiteral("Application")));
    dialog.resize(std::max(dialog.width(), 900), dialog.height());
    for (auto* parent = check->parentWidget(); parent != nullptr; parent = parent->parentWidget()) {
      if (auto* scroll = qobject_cast<QScrollArea*>(parent)) {
        scroll->ensureWidgetVisible(check, 50, 150);
        break;
      }
    }
    QApplication::processEvents();
    CHECK(check->isVisible());
    ensure_artifact_dir();
    dialog.grab().save(QStringLiteral("test-artifacts/preferences-network-home-screen-thumbnails.png"));
    check->setChecked(false);
  });
  CHECK(!patchy::ui::stored_start_panel_network_thumbnails());
  CHECK(patchy::ui::app_settings().contains(key));
  CHECK(!thumbnails.network_reads_enabled());

  // Cancel leaves the stored choice alone.
  run_preferences_dialog(window, /*accept=*/false, [&](QDialog& dialog) {
    auto* check = find_check(dialog);
    CHECK(check != nullptr && !check->isChecked());
    if (check != nullptr) {
      check->setChecked(true);
    }
  });
  CHECK(!patchy::ui::stored_start_panel_network_thumbnails());
  CHECK(!thumbnails.network_reads_enabled());

  // A window built with the choice stored starts with it.
  {
    MainWindow second;
    show_window(second);
    CHECK(!panel_parts(second).panel->recent_thumbnails().network_reads_enabled());
  }

  // On again.
  run_preferences_dialog(window, /*accept=*/true, [&](QDialog& dialog) {
    auto* check = find_check(dialog);
    CHECK(check != nullptr);
    if (check != nullptr) {
      check->setChecked(true);
    }
  });
  CHECK(patchy::ui::stored_start_panel_network_thumbnails());
  CHECK(thumbnails.network_reads_enabled());
}

// The five files of GitHub issue 759 (third-party, so local only).
void ui_recent_thumbnails_picture_reported_jpeg_tiffs_if_available() {
  using namespace patchy::test::ui;
  const std::vector<const char*> names{"attached-blue-jpg-mac-pyramid.tif", "convertico-blue-tiff-jpeg-comp.tif",
                                       "shapes_jpg.tif", "shapes_gray_jpg.tif", "shapes_ycbcr_jpg.tif"};
  for (const auto* name : names) {
    patchy::test::skip_unless_exists(patchy::test::local_format_fixture_path("tiff-jpeg", name));
  }
  EnvironmentGuard cache_guard("PATCHY_RECENT_THUMBNAILS_DIR", fresh_cache_dir(QStringLiteral("issue-759-cache")));
  const auto root = scratch_file(QStringLiteral("issue-759"));
  CHECK(QDir().mkpath(root));
  RecentThumbnailCache cache;
  for (const auto* name : names) {
    const auto path = root + QLatin1Char('/') + QString::fromLatin1(name);
    QFile::remove(path);
    CHECK(QFile::copy(patchy::ui::to_qstring(patchy::test::local_format_fixture_path("tiff-jpeg", name)), path));
    write_old_marker(path);
    const auto decoded = patchy::ui::tiff_jpeg::read_jpeg_compressed_tiff(to_vector(read_bytes(path)));
    stored_picture(cache, path, decoded.image.size());
  }
}

// An SVG keeps the worker's drawing, which fills the cell, after Patchy opened it; a small
// canvas picture an earlier build stored is replaced, and nothing else is made again.
void ui_recent_thumbnails_opened_svg_keeps_its_drawing() {
  using namespace patchy::test::ui;
  GridTestSettings settings;
  settings.set_grid(true);
  EnvironmentGuard cache_guard("PATCHY_RECENT_THUMBNAILS_DIR", fresh_cache_dir(QStringLiteral("svg-cache")));
  const auto root = scratch_file(QStringLiteral("svg-pictures"));
  CHECK(QDir().mkpath(root));
  const auto in_root = [&](const char* name) { return root + QLatin1Char('/') + QString::fromLatin1(name); };
  constexpr int kSide = patchy::ui::kRecentThumbnailStoredSide;
  const auto opened = write_bytes(in_root("opened.svg"), QByteArray(kSvgText));
  const auto earlier = write_bytes(in_root("earlier.svgz"), gzip_bytes(QByteArray(kSvgText)));
  const auto png = write_png(in_root("small.png"), QColor(90, 160, 60), QSize(40, 20));
  settings.set_recent({opened, earlier, png});
  // What an earlier build left: the canvas picture over the drawing. The PNG's picture is as
  // small, and current: only drawn kinds are looked at again.
  QImage canvas_picture(40, 20, QImage::Format_RGB32);
  canvas_picture.fill(QColor(200, 30, 30));
  write_cache_picture(earlier, canvas_picture);
  write_cache_picture(png, canvas_picture);

  {
    MainWindow window;
    show_window_empty(window);
    window.resize(1280, 860);
    auto parts = panel_parts(window);
    auto& thumbnails = parts.panel->recent_thumbnails();
    CHECK(process_events_until([&] { return parts.list->count() == 3; }));
    CHECK(all_thumbnails_settled(parts));
    CHECK(wait_until_idle(thumbnails));
    CHECK(stored_size(opened) == QSize(kSide, kSide / 2));
    CHECK(stored_size(earlier) == QSize(kSide, kSide / 2));
    CHECK(near_color(center_color(*thumbnails.image(earlier)), QColor(0x20, 0x60, 0xd0)));
    CHECK(stored_size(png) == QSize(40, 20));
    CHECK(near_color(center_color(*thumbnails.image(png)), QColor(200, 30, 30)));

    // Opened and closed: the picture is still the drawing, on disk and in the cell.
    MainWindowTestAccess::open_document_path(window, opened);
    CHECK(parts.tabs->count() == 1);
    CHECK(process_events_until([&] { return !require_canvas(window)->current_composite().isNull(); }, 10000));
    CHECK(MainWindowTestAccess::close_document_tab(window, 0));
    CHECK(process_events_until([&] { return parts.panel->isVisible(); }));
    CHECK(all_thumbnails_settled(parts));
    CHECK(wait_until_idle(thumbnails));
    process_events_for(50);
    CHECK(stored_size(opened) == QSize(kSide, kSide / 2));
    CHECK(thumbnails.image(opened) != nullptr && thumbnails.image(opened)->width() > 40);
  }

  // The cache alone. A document picture stored before anything was drawn gives the drawing.
  RecentThumbnailCache cache;
  const auto fresh = write_bytes(in_root("fresh.svg"), QByteArray(kSvgText) + "<!-- fresh -->");
  cache.store(fresh, canvas_picture);
  CHECK(wait_until_idle(cache));
  CHECK(process_events_until([&] { return cache.state(fresh) == RecentThumbnailState::ready; }));
  CHECK(stored_size(fresh) == QSize(kSide, kSide / 2));
  CHECK(cache.loads_in_flight() == 0);

  // An SVG the worker does not draw (it may name another file) shows the document picture, and
  // later looks neither lose it nor try to draw the file again.
  const auto undrawable = write_bytes(
      in_root("undrawable.svg"),
      QByteArray("<!DOCTYPE svg [<!ENTITY e \"x\">]><svg xmlns=\"http://www.w3.org/2000/svg\" width=\"40\" "
                 "height=\"20\"><rect width=\"40\" height=\"20\" fill=\"red\"/></svg>"));
  cache.store(undrawable, canvas_picture);
  CHECK(wait_until_idle(cache));
  CHECK(process_events_until([&] { return cache.state(undrawable) == RecentThumbnailState::ready; }));
  CHECK(stored_size(undrawable) == QSize(40, 20));
  const int reads = patchy::ui::recent_thumbnail_document_reads_for_testing();
  RecentThumbnailCache next;
  CHECK(settled_state(next, undrawable) == RecentThumbnailState::ready);
  CHECK(near_color(center_color(*next.image(undrawable)), QColor(200, 30, 30)));
  CHECK(wait_until_idle(next));
  CHECK(patchy::ui::recent_thumbnail_document_reads_for_testing() == reads);

  // Removing the entry while its stored picture waits for the drawing leaves nothing behind.
  const auto removed = write_bytes(in_root("removed.svg"), QByteArray(kSvgText) + "<!-- removed -->");
  next.store(removed, canvas_picture);
  next.forget({removed});
  CHECK(wait_until_idle(next));
  process_events_for(50);
  CHECK(stored_size(removed).isEmpty());
  CHECK(next.loads_in_flight() == 0);
}

#ifdef PATCHY_HAVE_QT_PDF
// A PDF keeps the worker's page-1 render after Patchy opened it: the canvas carries the Import
// PDF choices (here Grayscale), which are not the file's (GitHub issue 850). A PDF saved from
// the gray document is drawn from the saved file, so it is gray; one the worker cannot draw
// (a password) keeps the canvas picture, and later looks do not try to draw it again.
void ui_recent_thumbnails_opened_pdf_keeps_its_page_one() {
  using namespace patchy::test::ui;
  GridTestSettings settings;
  settings.set_grid(true);
  SettingsValueRestorer color_mode(QStringLiteral("imports/pdfColorMode"));
  SettingsValueRestorer pdf_mode(QStringLiteral("imports/pdfMode"));
  SettingsValueRestorer pages_target(QStringLiteral("imports/pdfPagesTarget"));
  SettingsValueRestorer resolution(QStringLiteral("imports/pdfResolution"));
  SettingsValueRestorer pdf_ocr(QStringLiteral("imports/pdfOcr"));
  EnvironmentGuard cache_guard("PATCHY_RECENT_THUMBNAILS_DIR", fresh_cache_dir(QStringLiteral("pdf-cache")));
  const auto root = scratch_file(QStringLiteral("pdf-pictures"));
  CHECK(QDir().mkpath(root));
  const auto in_root = [&](const char* name) { return root + QLatin1Char('/') + QString::fromLatin1(name); };
  constexpr int kSide = patchy::ui::kRecentThumbnailStoredSide;
  const QColor red(210, 40, 40);
  const auto is_gray = [](QColor color) {
    return std::abs(color.red() - color.green()) <= 6 && std::abs(color.green() - color.blue()) <= 6;
  };
  const auto opened = write_pdf(in_root("opened.pdf"), {red});
  const auto saved = in_root("saved-gray.pdf");
  QFile::remove(saved);
  settings.set_recent({opened});

  {
    MainWindow window;
    show_window_empty(window);
    window.resize(1280, 860);
    auto parts = panel_parts(window);
    auto& thumbnails = parts.panel->recent_thumbnails();
    CHECK(process_events_until([&] { return parts.list->count() == 1; }));
    CHECK(all_thumbnails_settled(parts));
    CHECK(wait_until_idle(thumbnails));

    // Opened in Grayscale: the canvas is gray, the stored picture is the file's red page 1.
    auto drove = std::make_shared<bool>(false);
    when_dialog_visible(QStringLiteral("pdfImportDialog"), [drove](QDialog& dialog) {
      auto* combo = dialog.findChild<QComboBox*>(QStringLiteral("pdfImportColorModeCombo"));
      auto* import_button = dialog.findChild<QPushButton*>(QStringLiteral("pdfImportButton"));
      CHECK(combo != nullptr && import_button != nullptr);
      if (combo == nullptr || import_button == nullptr) {
        dialog.reject();
        return;
      }
      const int row = combo->findData(QStringLiteral("grayscale"));
      CHECK(row >= 0);
      combo->setCurrentIndex(row);
      if (auto* ocr = dialog.findChild<QCheckBox*>(QStringLiteral("pdfImportOcrCheck")); ocr != nullptr) {
        ocr->setChecked(false);
      }
      QApplication::processEvents();
      import_button->click();
      *drove = true;
    });
    MainWindowTestAccess::open_document_path(window, opened);
    CHECK(*drove);
    CHECK(process_events_until([&] { return parts.tabs->count() > 0; }, 10000));
    CHECK(parts.tabs->count() == 1);
    CHECK(process_events_until([&] { return !require_canvas(window)->current_composite().isNull(); }, 10000));
    const auto canvas = require_canvas(window)->current_composite();
    CHECK(is_gray(center_color(canvas)));
    CHECK(wait_until_idle(thumbnails));
    process_events_for(50);
    CHECK(stored_size(opened) == QSize(kSide, kSide / 2));

    // Saved as a PDF from the gray document: that file's picture is gray.
    CHECK(MainWindowTestAccess::save_document_to_path(window, saved, patchy::ui::ImageSaveOptions{}));
    CHECK(QFileInfo::exists(saved));
    CHECK(wait_until_idle(thumbnails));
    process_events_for(50);

    CHECK(MainWindowTestAccess::close_document_tab(window, 0));
    CHECK(process_events_until([&] { return parts.panel->isVisible(); }));
    CHECK(all_thumbnails_settled(parts));
    CHECK(wait_until_idle(thumbnails));
    process_events_for(50);
    CHECK(stored_size(opened) == QSize(kSide, kSide / 2));
    CHECK(thumbnails.image(opened) != nullptr);
    if (const auto* image = thumbnails.image(opened); image != nullptr) {
      std::cout << "[i850] opened in Grayscale: stored " << stored_size(opened).width() << " x "
                << stored_size(opened).height() << ", center " << center_color(*image).name().toStdString() << "\n";
      CHECK(near_color(center_color(*image), red));
    }
    const auto saved_picture = stored_size(saved);
    CHECK(saved_picture.width() == kSide || saved_picture.height() == kSide);
    QImage saved_image;
    CHECK(saved_image.load(patchy::ui::recent_thumbnail_cache_file(saved), "PNG"));
    if (!saved_image.isNull()) {
      std::cout << "[i850] saved as PDF: stored " << saved_image.width() << " x " << saved_image.height()
                << ", center " << center_color(saved_image).name().toStdString() << "\n";
      CHECK(is_gray(center_color(saved_image)));
    }
    // The Home Screen as the user sees it now, for the issue's before and after pictures.
    CHECK(window.grab().save(scratch_file(QStringLiteral("issue-850-home-screen.png")), "PNG"));
  }

  // The cache alone. A gray canvas picture stored for a color PDF gives the page; one an
  // earlier build stored over the page is replaced at the next look.
  QImage canvas_picture(40, 20, QImage::Format_RGB32);
  canvas_picture.fill(QColor(90, 90, 90));
  RecentThumbnailCache cache;
  const auto fresh = write_pdf(in_root("fresh.pdf"), {red});
  cache.store(fresh, canvas_picture);
  CHECK(wait_until_idle(cache));
  CHECK(process_events_until([&] { return cache.state(fresh) == RecentThumbnailState::ready; }));
  CHECK(stored_size(fresh) == QSize(kSide, kSide / 2));
  CHECK(cache.image(fresh) != nullptr && near_color(center_color(*cache.image(fresh)), red));
  const auto earlier = write_pdf(in_root("earlier.pdf"), {red});
  write_cache_picture(earlier, canvas_picture);
  CHECK(settled_state(cache, earlier) == RecentThumbnailState::ready);
  CHECK(wait_until_idle(cache));
  CHECK(stored_size(earlier) == QSize(kSide, kSide / 2));
  CHECK(near_color(center_color(*cache.image(earlier)), red));

  // A PDF that needs a password shows the canvas picture, and later looks neither lose it nor
  // render the file again.
  const auto locked = write_bytes(in_root("locked.pdf"), encrypted_aesv2_pdf_bytes());
  cache.store(locked, canvas_picture);
  CHECK(wait_until_idle(cache));
  CHECK(process_events_until([&] { return cache.state(locked) == RecentThumbnailState::ready; }));
  CHECK(stored_size(locked) == QSize(40, 20));
  CHECK(QFileInfo::exists(marker_file(locked)));
  const int reads = patchy::ui::recent_thumbnail_document_reads_for_testing();
  RecentThumbnailCache next;
  CHECK(settled_state(next, locked) == RecentThumbnailState::ready);
  CHECK(near_color(center_color(*next.image(locked)), QColor(90, 90, 90)));
  CHECK(wait_until_idle(next));
  CHECK(patchy::ui::recent_thumbnail_document_reads_for_testing() == reads);
}
#endif

// The cell draws the transparency checkerboard behind a transparent picture's own area, and
// behind nothing else.
void ui_start_panel_recent_grid_shows_transparency_as_a_checkerboard() {
  using namespace patchy::test::ui;
  GridTestSettings settings;
  settings.set_grid(true);
  EnvironmentGuard cache_guard("PATCHY_RECENT_THUMBNAILS_DIR", fresh_cache_dir(QStringLiteral("checker-cache")));
  // Wide pictures, so the box has room above and below them. The left half is clear.
  QImage half(400, 100, QImage::Format_ARGB32_Premultiplied);
  half.fill(Qt::transparent);
  {
    QPainter painter(&half);
    painter.fillRect(QRect(200, 0, 200, 100), QColor(210, 60, 60));
  }
  const auto transparent = scratch_file(QStringLiteral("checker-transparent.png"));
  CHECK(half.save(transparent, "PNG"));
  const auto opaque = write_png(scratch_file(QStringLiteral("checker-opaque.png")), QColor(60, 90, 210), QSize(400, 100));
  settings.set_recent({transparent, opaque});

  MainWindow window;
  show_window_empty(window);
  window.resize(1280, 860);
  auto parts = panel_parts(window);
  auto& thumbnails = parts.panel->recent_thumbnails();
  CHECK(process_events_until([&] { return parts.list->count() == 2; }));
  CHECK(all_thumbnails_settled(parts));
  // Told from the loaded picture's format, so a paint never scans pixels.
  CHECK(thumbnails.image(transparent)->hasAlphaChannel());
  CHECK(!thumbnails.image(opaque)->hasAlphaChannel());

  const auto check_theme = [&](const char* artifact) {
    parts.list->viewport()->repaint();
    const QImage shot = parts.list->viewport()->grab().toImage().convertToFormat(QImage::Format_RGB32);
    const auto dark = patchy::ui::checkerboard_dark_square();
    const auto light = patchy::ui::checkerboard_light_square();
    const auto count_squares = [&](const QRect& area) {
      int dark_pixels = 0;
      int light_pixels = 0;
      for (int y = area.top(); y <= area.bottom(); ++y) {
        for (int x = area.left(); x <= area.right(); ++x) {
          dark_pixels += shot.pixelColor(x, y) == dark ? 1 : 0;
          light_pixels += shot.pixelColor(x, y) == light ? 1 : 0;
        }
      }
      return std::pair(dark_pixels, light_pixels);
    };
    const auto box = RecentFileList::grid_picture_rect(parts.list->visualItemRect(parts.list->item(0)));
    const int picture_height = (box.width() - 2) / 4;
    const QRect clear_half(box.left() + 4, box.center().y() - picture_height / 2 + 3, box.width() / 2 - 8,
                           picture_height - 6);
    const auto [dark_pixels, light_pixels] = count_squares(clear_half);
    const int pixels = clear_half.width() * clear_half.height();
    CHECK(dark_pixels + light_pixels == pixels);  // nothing but the two squares
    CHECK(dark_pixels > pixels / 3 && light_pixels > pixels / 3);
    // Above and below the picture the box keeps its own background.
    const QRect above(box.left() + 2, box.top() + 2, box.width() - 4, box.height() / 2 - picture_height / 2 - 6);
    const QRect below(box.left() + 2, box.center().y() + picture_height / 2 + 4, box.width() - 4, above.height());
    CHECK(count_squares(above) == std::pair(0, 0));
    CHECK(count_squares(below) == std::pair(0, 0));
    CHECK(near_color(shot.pixelColor(box.left() + box.width() * 3 / 4, box.center().y()), QColor(210, 60, 60)));
    // An opaque picture has none, its edges included.
    const auto other = RecentFileList::grid_picture_rect(parts.list->visualItemRect(parts.list->item(1)));
    CHECK(count_squares(other) == std::pair(0, 0));
    save_widget_artifact(artifact, window);
  };
  check_theme("ui_start_panel_recent_grid_checkerboard");
}

// List, then Grid: the pictures are still there, on disk and loaded, and nothing is asked for
// or decoded again. Loads still queued when the list is chosen finish.
void ui_start_panel_recent_list_then_grid_keeps_the_pictures() {
  using namespace patchy::test::ui;
  GridTestSettings settings;
  settings.set_grid(true);
  const auto cache_dir = fresh_cache_dir(QStringLiteral("list-then-grid-cache"));
  EnvironmentGuard cache_guard("PATCHY_RECENT_THUMBNAILS_DIR", cache_dir);
  QStringList recent;
  for (int index = 0; index < 5; ++index) {
    recent << write_png(scratch_file(QStringLiteral("keep-%1.png").arg(index)),
                        QColor::fromHsv(index * 60, 170, 210), QSize(1600, 1200));
  }
  recent << copy_fixture("xcf", "groups.xcf", scratch_file(QStringLiteral("keep.xcf")));
  settings.set_recent(recent);

  MainWindow window;
  show_window_empty(window);
  window.resize(1280, 860);
  auto parts = panel_parts(window);
  auto& thumbnails = parts.panel->recent_thumbnails();
  CHECK(process_events_until([&] { return parts.list->count() == recent.size(); }));
  CHECK(all_thumbnails_settled(parts));
  CHECK(wait_until_idle(thumbnails));
  const int requests = thumbnails.requests_made();
  const int opens = patchy::ui::recent_thumbnail_file_opens_for_testing();
  for (int round = 0; round < 2; ++round) {
    click(*parts.list_button, parts.list_button->rect().center());
    CHECK(!parts.panel->recent_grid_view() && !patchy::ui::stored_start_panel_recent_grid_view());
    process_events_for(150);
    CHECK(wait_until_idle(thumbnails));
    for (const auto& path : recent) {
      CHECK(QFileInfo::exists(patchy::ui::recent_thumbnail_cache_file(path)));
      CHECK(thumbnails.image(path) != nullptr);
    }
    click(*parts.grid_button, parts.grid_button->rect().center());
    // The first paint of the grid already has every picture.
    for (const auto& path : recent) {
      CHECK(thumbnails.state(path) == RecentThumbnailState::ready && thumbnails.image(path) != nullptr);
    }
    process_events_for(50);
    CHECK(wait_until_idle(thumbnails));
  }
  CHECK(thumbnails.requests_made() == requests);
  CHECK(patchy::ui::recent_thumbnail_file_opens_for_testing() == opens);

  // In the list a removed entry still takes its picture with it.
  click(*parts.list_button, parts.list_button->rect().center());
  auto without_first = recent;
  without_first.removeFirst();
  settings.set_recent(without_first);
  CHECK(process_events_until(
      [&] { return !QFileInfo::exists(patchy::ui::recent_thumbnail_cache_file(recent[0])); }, 8000));
  CHECK(QFileInfo::exists(patchy::ui::recent_thumbnail_cache_file(recent[1])));
}

// Quitting in list view deletes the pictures; quitting in the grid keeps them; a quit that
// never came is made up for after the next start in list view. An unattended run, and a window
// in the list while another Patchy has since chosen the grid, delete nothing.
void ui_start_panel_recent_list_deletes_the_pictures_at_quit() {
  using namespace patchy::test::ui;
  GridTestSettings settings;
  settings.set_grid(true);
  const auto cache_dir = fresh_cache_dir(QStringLiteral("quit-cache"));
  EnvironmentGuard cache_guard("PATCHY_RECENT_THUMBNAILS_DIR", cache_dir);
  auto recent = seed_recent_pictures(settings, QStringLiteral("quit"), 3);
  // One file without a picture: its marker goes with the pictures.
  recent << write_bytes(scratch_file(QStringLiteral("quit-broken.png")), QByteArray(2048, 'z'));
  settings.set_recent(recent);
  const auto cached = [&] { return QDir(cache_dir).entryList({QStringLiteral("*.png"), QStringLiteral("*.none")}, QDir::Files).size(); };
  const auto foreign = cache_dir + QStringLiteral("/notes.txt");
  const auto fill = [&](MainWindow& window, PanelParts& parts) {
    show_window_empty(window);
    window.resize(1280, 860);
    parts = panel_parts(window);
    CHECK(process_events_until([&] { return parts.list->count() == recent.size(); }));
    CHECK(all_thumbnails_settled(parts));
    CHECK(wait_until_idle(parts.panel->recent_thumbnails()));
    CHECK(cached() == recent.size());
  };
  const auto quit = [](MainWindow& window) {
    CHECK(window.close());
    // What main() waits for after the event loop.
    CHECK(patchy::ui::wait_for_tracked_background_workers(std::chrono::seconds(8)));
  };

  {
    MainWindow window;
    PanelParts parts;
    fill(window, parts);
    write_bytes(foreign, QByteArray("mine"));
    quit(window);
    CHECK(cached() == recent.size());  // the grid keeps them for the next start
  }
  {
    MainWindow window;
    PanelParts parts;
    fill(window, parts);
    click(*parts.list_button, parts.list_button->rect().center());
    // Another Patchy chooses the grid: its pictures stay.
    settings.set_grid(true);
    quit(window);
    CHECK(cached() == recent.size());
  }
  {
    MainWindow window;
    PanelParts parts;
    fill(window, parts);
    click(*parts.list_button, parts.list_button->rect().center());
    CHECK(cached() == recent.size());
    window.set_cli_automation_mode(true);
    quit(window);
    CHECK(cached() == recent.size());
    window.set_cli_automation_mode(false);
    settings.set_grid(true);
  }
  {
    MainWindow window;
    PanelParts parts;
    fill(window, parts);
    click(*parts.list_button, parts.list_button->rect().center());
    quit(window);
    CHECK(cached() == 0);
    CHECK(QFileInfo::exists(foreign));  // only what the cache wrote
    for (const auto& path : recent) {
      CHECK(QFileInfo::exists(path));
    }
    settings.set_grid(true);
  }

  // A quit that never came (the window goes without a close event).
  {
    MainWindow window;
    PanelParts parts;
    fill(window, parts);
    click(*parts.list_button, parts.list_button->rect().center());
  }
  CHECK(cached() == recent.size());
  {
    MainWindow window;
    show_window_empty(window);
    auto parts = panel_parts(window);
    CHECK(!parts.panel->recent_grid_view());
    process_events_for(300);
    CHECK(cached() == recent.size());  // housekeeping, so never during startup
    CHECK(process_events_until([&] { return cached() == 0; }, patchy::ui::kRecentThumbnailSweepDelayMs + 6000));
    CHECK(QFileInfo::exists(foreign));
  }

  // The same start, but the grid is shown before that moment: its pictures stay until quit.
  settings.set_grid(true);
  {
    MainWindow window;
    PanelParts parts;
    fill(window, parts);
    click(*parts.list_button, parts.list_button->rect().center());
  }
  {
    MainWindow window;
    show_window_empty(window);
    window.resize(1280, 860);
    auto parts = panel_parts(window);
    CHECK(process_events_until([&] { return parts.list->count() == recent.size(); }));
    click(*parts.grid_button, parts.grid_button->rect().center());
    CHECK(all_thumbnails_settled(parts));
    click(*parts.list_button, parts.list_button->rect().center());
    process_events_for(patchy::ui::kRecentThumbnailSweepDelayMs + 800);
    CHECK(wait_until_idle(parts.panel->recent_thumbnails()));
    CHECK(cached() == recent.size());
    quit(window);
    CHECK(cached() == 0);
  }
}

// Preferences > Application > Keep Home Screen thumbnails in List view (off by default; GitHub
// issue 750). On: a quit in list view and the sweep after a start in list view keep the pictures,
// the sweep still removes a picture no entry owns, and a removed entry and Clear still delete
// theirs. The setting is read when it is used, so another Patchy's change counts.
void ui_start_panel_recent_list_keeps_the_pictures_when_preferences_says_so() {
  using namespace patchy::test::ui;
  GridTestSettings settings;
  const auto key = QStringLiteral("startPanel/keepThumbnailsInListView");
  SettingsValueRestorer keep_restorer(key);
  const auto set_keep = [](bool keep) {
    patchy::ui::set_stored_start_panel_keep_thumbnails_in_list_view(keep);
    patchy::ui::app_settings().sync();
  };
  set_keep(false);
  CHECK(!patchy::ui::app_settings().contains(key));  // off is no key
  CHECK(!patchy::ui::stored_start_panel_keep_thumbnails_in_list_view());
  settings.set_grid(true);
  const auto cache_dir = fresh_cache_dir(QStringLiteral("keep-cache"));
  EnvironmentGuard cache_guard("PATCHY_RECENT_THUMBNAILS_DIR", cache_dir);
  auto recent = seed_recent_pictures(settings, QStringLiteral("kept"), 4);
  // One file without a picture: its marker is kept and deleted with the pictures.
  recent << write_bytes(scratch_file(QStringLiteral("kept-broken.png")), QByteArray(2048, 'z'));
  settings.set_recent(recent);
  const auto cached = [&] {
    return QDir(cache_dir).entryList({QStringLiteral("*.png"), QStringLiteral("*.none")}, QDir::Files).size();
  };
  // A picture no recent entry owns, under a name the cache writes.
  const auto orphan = QDir(cache_dir).filePath(QString(40, QLatin1Char('a')) + QStringLiteral(".png"));
  const auto fill = [&](MainWindow& window, PanelParts& parts) {
    show_window_empty(window);
    window.resize(1280, 860);
    parts = panel_parts(window);
    CHECK(parts.panel->recent_grid_view());  // the grid was stored before the window was built
    CHECK(process_events_until([&] { return parts.list->count() == recent.size(); }));
    CHECK(all_thumbnails_settled(parts));
    CHECK(wait_until_idle(parts.panel->recent_thumbnails()));
    CHECK(cached() == recent.size());
  };
  const auto quit = [](MainWindow& window) {
    CHECK(window.close());
    // What main() waits for after the event loop.
    CHECK(patchy::ui::wait_for_tracked_background_workers(std::chrono::seconds(8)));
  };

  // On: quitting in list view keeps every picture and marker.
  set_keep(true);
  CHECK(patchy::ui::app_settings().value(key).toBool());
  {
    MainWindow window;
    PanelParts parts;
    fill(window, parts);
    click(*parts.list_button, parts.list_button->rect().center());
    quit(window);
    CHECK(cached() == recent.size());
  }

  // The next start, in list view: the sweep keeps them too and removes only the orphan.
  write_png(orphan, QColor(1, 2, 3), QSize(8, 8));
  {
    MainWindow window;
    show_window_empty(window);
    window.resize(1280, 860);
    auto parts = panel_parts(window);
    auto& thumbnails = parts.panel->recent_thumbnails();
    CHECK(!parts.panel->recent_grid_view());
    CHECK(process_events_until([&] { return parts.list->count() == recent.size(); }));
    process_events_for(300);
    CHECK(QFileInfo::exists(orphan));  // housekeeping, so never during startup
    CHECK(process_events_until([&] { return !QFileInfo::exists(orphan); },
                               patchy::ui::kRecentThumbnailSweepDelayMs + 6000));
    CHECK(wait_until_idle(thumbnails));
    CHECK(cached() == recent.size());

    // Grid: the pictures are there without one file being read again.
    const int opens = patchy::ui::recent_thumbnail_file_opens_for_testing();
    const int reads = patchy::ui::recent_thumbnail_document_reads_for_testing();
    click(*parts.grid_button, parts.grid_button->rect().center());
    CHECK(all_thumbnails_settled(parts));
    CHECK(wait_until_idle(thumbnails));
    for (int index = 0; index < 4; ++index) {
      CHECK(thumbnails.state(recent[index]) == RecentThumbnailState::ready);
    }
    CHECK(patchy::ui::recent_thumbnail_file_opens_for_testing() == opens);
    CHECK(patchy::ui::recent_thumbnail_document_reads_for_testing() == reads);

    // Back in the list, an entry that leaves it still takes its picture with it.
    click(*parts.list_button, parts.list_button->rect().center());
    auto without_first = recent;
    without_first.removeFirst();
    settings.set_recent(without_first);
    CHECK(process_events_until(
        [&] { return !QFileInfo::exists(patchy::ui::recent_thumbnail_cache_file(recent[0])); }, 8000));
    CHECK(wait_until_idle(thumbnails));
    CHECK(cached() == recent.size() - 1);

    // File > Open Recent File > Clear Recent Files deletes the rest, markers included.
    auto* clear_action = window.findChild<QAction*>(QStringLiteral("fileClearRecentAction"));
    CHECK(clear_action != nullptr);
    if (clear_action != nullptr) {
      clear_action->trigger();
    }
    CHECK(process_events_until([&] { return cached() == 0; }, 8000));
    quit(window);
    for (const auto& path : recent) {
      CHECK(QFileInfo::exists(path));  // the files themselves stay
    }
  }
  settings.set_recent(recent);

  // Read when it is used. Another Patchy turns it off while this one is in the list: the quit
  // deletes. Turned on the same way, the quit keeps.
  settings.set_grid(true);
  {
    MainWindow window;
    PanelParts parts;
    fill(window, parts);
    click(*parts.list_button, parts.list_button->rect().center());
    set_keep(false);
    quit(window);
    CHECK(cached() == 0);
  }
  settings.set_grid(true);
  {
    MainWindow window;
    PanelParts parts;
    fill(window, parts);
    click(*parts.list_button, parts.list_button->rect().center());
    set_keep(true);
    quit(window);
    CHECK(cached() == recent.size());
  }

  // An unattended run in list view deletes nothing, the orphan included.
  write_png(orphan, QColor(1, 2, 3), QSize(8, 8));
  {
    MainWindow window;
    show_window_empty(window);
    window.set_cli_automation_mode(true);
    process_events_for(patchy::ui::kRecentThumbnailSweepDelayMs + 800);
    CHECK(wait_until_idle(panel_parts(window).panel->recent_thumbnails()));
    CHECK(QFileInfo::exists(orphan));
    CHECK(cached() == recent.size() + 1);
    quit(window);
    CHECK(cached() == recent.size() + 1);
    window.set_cli_automation_mode(false);
  }
}

// The checkbox in Preferences > Application is off by default and stores the choice.
void ui_preferences_keep_home_screen_thumbnails_saves_the_choice() {
  using namespace patchy::test::ui;
  using patchy::test::ui::app_shell_support::run_preferences_dialog;
  const auto key = QStringLiteral("startPanel/keepThumbnailsInListView");
  SettingsValueRestorer keep_restorer(key);
  {
    auto store = patchy::ui::app_settings();
    store.remove(key);
    store.sync();
  }
  const auto find_check = [](QDialog& dialog) {
    return dialog.findChild<QCheckBox*>(QStringLiteral("preferencesKeepRecentThumbnailsInListCheck"));
  };
  MainWindow window;
  show_window(window);
  run_preferences_dialog(window, /*accept=*/true, [&](QDialog& dialog) {
    auto* check = find_check(dialog);
    CHECK(check != nullptr);
    if (check == nullptr) {
      return;
    }
    CHECK(!check->isChecked());
    CHECK(check->text() == QStringLiteral("Keep Home Screen thumbnails in List view"));
    CHECK(check->toolTip().contains(QStringLiteral("List view")));
    check->setChecked(true);
    // Visual record: the row in the Application page.
    CHECK(select_preferences_page(dialog, QStringLiteral("Application")));
    dialog.resize(std::max(dialog.width(), 900), dialog.height());
    for (auto* parent = check->parentWidget(); parent != nullptr; parent = parent->parentWidget()) {
      if (auto* scroll = qobject_cast<QScrollArea*>(parent)) {
        scroll->ensureWidgetVisible(check, 50, 150);
        break;
      }
    }
    QApplication::processEvents();
    CHECK(check->isVisible());
    ensure_artifact_dir();
    dialog.grab().save(QStringLiteral("test-artifacts/preferences-keep-home-screen-thumbnails.png"));
    const auto top_left = check->mapTo(&dialog, QPoint(0, 0));
    std::cout << "[i750] keep checkbox at " << top_left.x() << "," << top_left.y() << " size " << check->width()
              << " x " << check->height() << " in a dialog of " << dialog.width() << " x " << dialog.height() << "\n";
  });
  CHECK(patchy::ui::stored_start_panel_keep_thumbnails_in_list_view());
  CHECK(patchy::ui::app_settings().value(key).toBool());

  // Cancel leaves the stored choice alone.
  run_preferences_dialog(window, /*accept=*/false, [&](QDialog& dialog) {
    auto* check = find_check(dialog);
    CHECK(check != nullptr && check->isChecked());
    if (check != nullptr) {
      check->setChecked(false);
    }
  });
  CHECK(patchy::ui::stored_start_panel_keep_thumbnails_in_list_view());

  // Off again is stored as no key at all, which is what a new profile has.
  run_preferences_dialog(window, /*accept=*/true, [&](QDialog& dialog) {
    auto* check = find_check(dialog);
    CHECK(check != nullptr && check->isChecked());
    if (check != nullptr) {
      check->setChecked(false);
    }
  });
  CHECK(!patchy::ui::stored_start_panel_keep_thumbnails_in_list_view());
  CHECK(!patchy::ui::app_settings().contains(key));
}

// The Clear button beside the heading asks first; Cancel (the default) changes nothing, and
// Clear Recent Files does what the menu's command does, which still never asks.
void ui_start_panel_clear_button_asks_before_clearing() {
  using namespace patchy::test::ui;
  GridTestSettings settings;
  settings.set_grid(true);
  EnvironmentGuard cache_guard("PATCHY_RECENT_THUMBNAILS_DIR", fresh_cache_dir(QStringLiteral("clear-cache")));
  const auto recent = seed_recent_pictures(settings, QStringLiteral("clear"), 4);
  const auto stored = [] {
    auto store = patchy::ui::app_settings();
    store.sync();
    return store.value(QStringLiteral("recentFiles")).toStringList();
  };

  MainWindow window;
  show_window_empty(window);
  window.resize(1280, 860);
  auto parts = panel_parts(window);
  auto* clear = window.findChild<QToolButton*>(QStringLiteral("startPanelRecentClearButton"));
  auto* heading = window.findChild<QLabel*>(QStringLiteral("startPanelRecentLabel"));
  CHECK(clear != nullptr && heading != nullptr);
  CHECK(process_events_until([&] { return parts.list->count() == 4; }));
  CHECK(all_thumbnails_settled(parts));
  CHECK(wait_until_idle(parts.panel->recent_thumbnails()));
  CHECK(clear->isVisible());
  CHECK(clear->text() == QStringLiteral("Clear"));
  CHECK(clear->toolTip() == QStringLiteral("Clear Recent Files"));
  // Beside the heading, with the filter between it and List and Grid.
  const auto left = [&](const QWidget* widget) { return widget->mapTo(parts.panel, QPoint(0, 0)).x(); };
  CHECK(left(clear) >= left(heading) + heading->width());
  CHECK(left(clear) - (left(heading) + heading->width()) <= 16);
  CHECK(left(parts.filter) > left(clear) + clear->width());
  CHECK(left(parts.list_button) > left(parts.filter) + parts.filter->width() - 1);

  // Clears the whole list, whatever the filter shows.
  parts.filter->setText(QStringLiteral("clear-02"));
  QApplication::processEvents();
  CHECK(parts.list->count() == 1);
  int asked = 0;
  const auto answer_with = [&](bool accept) {
    QTimer::singleShot(0, guarded([&, accept] {
      auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
      CHECK(box != nullptr && box->objectName() == QStringLiteral("clearRecentFilesMessageBox"));
      if (box == nullptr) {
        return;
      }
      ++asked;
      auto* cancel = box->button(QMessageBox::Cancel);
      auto* confirm = box->findChild<QPushButton*>(QStringLiteral("clearRecentFilesConfirmButton"));
      CHECK(cancel != nullptr && confirm != nullptr);
      CHECK(box->defaultButton() == cancel);
      save_widget_artifact("ui_start_panel_clear_recent_files", *box);
      (accept ? static_cast<QAbstractButton*>(confirm) : cancel)->click();
    }));
    clear->click();
    QApplication::processEvents();
  };
  answer_with(false);
  CHECK(asked == 1);
  CHECK(stored() == recent);
  CHECK(parts.list->count() == 1 && parts.filter->text() == QStringLiteral("clear-02"));
  for (const auto& path : recent) {
    CHECK(QFileInfo::exists(patchy::ui::recent_thumbnail_cache_file(path)));
  }

  answer_with(true);
  CHECK(asked == 2);
  CHECK(stored().isEmpty());
  CHECK(!clear->isVisible() && !parts.list->isVisible() && !parts.filter->isVisible());
  CHECK(window.findChild<QAction*>(QStringLiteral("fileClearRecentAction")) == nullptr);
  CHECK(process_events_until(
      [&] {
        return std::none_of(recent.cbegin(), recent.cend(), [](const QString& path) {
          return QFileInfo::exists(patchy::ui::recent_thumbnail_cache_file(path));
        });
      },
      8000));
  for (const auto& path : recent) {
    CHECK(QFileInfo::exists(path));  // the files themselves stay
  }
  // The keyboard is still on something visible of the Home Screen, so Tab goes on from there
  // (the window's own focus: offscreen, no window is active after a modal dialog).
  auto* focus = window.focusWidget();
  std::cout << "[i750] focus after clearing: "
            << (focus != nullptr ? focus->objectName().toStdString() : std::string("none")) << ", active window "
            << (QApplication::activeWindow() == &window ? "yes" : "no") << "\n";
  CHECK(focus != nullptr && focus->isVisible() && (focus == parts.panel || parts.panel->isAncestorOf(focus)));
}

// Tab to the recent files, then the arrow keys and Enter, in the grid and in the list.
void ui_home_screen_arrow_keys_and_enter_open_recent_files() {
  using namespace patchy::test::ui;
  for (const bool grid : {true, false}) {
    GridTestSettings settings;
    settings.set_grid(grid);
    EnvironmentGuard cache_guard("PATCHY_RECENT_THUMBNAILS_DIR", fresh_cache_dir(QStringLiteral("keys-cache")));
    const auto recent = seed_recent_pictures(settings, QStringLiteral("keys"), 40);

    MainWindow window;
    show_window_empty(window);
    window.resize(1280, 860);
    auto parts = panel_parts(window);
    CHECK(process_events_until([&] { return parts.list->count() == 40; }));
    CHECK(!grid || all_thumbnails_settled(parts));  // the list asks for no picture
    CHECK(process_events_until([&] { return QApplication::focusWidget() == parts.filter; }));
    // The plate of a row or cell shows at its left edge, inside the outline.
    const auto plate_color = [&](int row) {
      parts.list->viewport()->repaint();
      const auto rect = parts.list->visualItemRect(parts.list->item(row));
      return parts.list->viewport()->grab().toImage().pixelColor(rect.left() + 5, rect.center().y());
    };
    const auto shows_selected = [&](int row) {
      return near_color(plate_color(row), patchy::ui::theme().selection_soft_bg, 3);
    };
    const auto key = [](Qt::Key value) {
      QTest::keyClick(QApplication::focusWidget(), value);
      QApplication::processEvents();
    };

    // A press on a file takes no focus into the list and shows no selection.
    const auto second = parts.list->visualItemRect(parts.list->item(1)).center();
    QTest::mousePress(parts.list->viewport(), Qt::LeftButton, Qt::NoModifier, second);
    CHECK(QApplication::focusWidget() != parts.list);
    QTest::mouseRelease(parts.list->viewport(), Qt::LeftButton, Qt::NoModifier, QPoint(-40, -40));
    QApplication::processEvents();
    CHECK(parts.tabs->count() == 0);
    CHECK(!shows_selected(2));
    parts.list->setCurrentRow(-1);

    // From the filter: Sort, its direction (GitHub issue 793), the List and Grid pair, the list.
    parts.filter->setFocus(Qt::OtherFocusReason);
    key(Qt::Key_Tab);
    key(Qt::Key_Tab);
    key(Qt::Key_Tab);
    key(Qt::Key_Tab);
    CHECK(QApplication::focusWidget() == parts.list);
    CHECK(parts.list->currentRow() == 0);
    CHECK(shows_selected(0) && !shows_selected(1));

    if (grid) {
      int columns = 1;
      while (parts.list->visualItemRect(parts.list->item(columns)).top() ==
             parts.list->visualItemRect(parts.list->item(0)).top()) {
        ++columns;
      }
      key(Qt::Key_Right);
      CHECK(parts.list->currentRow() == 1);
      key(Qt::Key_Down);
      CHECK(parts.list->currentRow() == 1 + columns);
      key(Qt::Key_Left);
      CHECK(parts.list->currentRow() == columns);
      key(Qt::Key_Up);
      CHECK(parts.list->currentRow() == 0);
      key(Qt::Key_Right);
    } else {
      key(Qt::Key_Down);
      key(Qt::Key_Down);
      CHECK(parts.list->currentRow() == 2);
      key(Qt::Key_Up);
    }
    CHECK(parts.list->currentRow() == 1);
    CHECK(shows_selected(1) && !shows_selected(0));
    save_widget_artifact(grid ? "ui_home_screen_keyboard_grid" : "ui_home_screen_keyboard_list", window);
    // The selection stays in view.
    key(Qt::Key_End);
    CHECK(parts.list->currentRow() == 39);
    CHECK(parts.list->viewport()->rect().contains(parts.list->visualItemRect(parts.list->item(39)).center()));
    key(Qt::Key_Home);
    CHECK(parts.list->currentRow() == 0);
    CHECK(parts.list->viewport()->rect().contains(parts.list->visualItemRect(parts.list->item(0)).center()));

    // The other view keeps the row; away from the list nothing is drawn selected.
    key(Qt::Key_Right);
    key(Qt::Key_Down);
    const int kept = parts.list->currentRow();
    const auto kept_path = parts.list->item(kept)->data(kRecentPathRole).toString();
    parts.filter->setFocus(Qt::OtherFocusReason);
    QApplication::processEvents();
    CHECK(!shows_selected(kept));
    parts.list->setFocus(Qt::BacktabFocusReason);
    QApplication::processEvents();
    CHECK(parts.list->currentRow() == kept && shows_selected(kept));

    // An entry that goes (removed here by another Patchy) leaves the keyboard on its file.
    auto without_first = recent;
    without_first.removeFirst();
    settings.set_recent(without_first);
    CHECK(process_events_until([&] { return parts.list->count() == 39; }, 6000));
    CHECK(QApplication::focusWidget() == parts.list);
    CHECK(parts.list->currentRow() == kept - 1);
    CHECK(parts.list->currentItem()->data(kRecentPathRole).toString() == kept_path);
    CHECK(shows_selected(kept - 1));

    key(Qt::Key_Return);
    CHECK(process_events_until([&] { return parts.tabs->count() == 1; }));
    CHECK(MainWindowTestAccess::active_session_path(window) == kept_path);
    CHECK(MainWindowTestAccess::close_document_tab(window, 0));
    CHECK(process_events_until([&] { return parts.panel->isVisible(); }));
    CHECK(parts.tabs->count() == 0);  // one document, not one per signal
    // Back on the Home Screen the filter has the keyboard, and Tab starts at the first file.
    std::cout << "[i750] focus after closing the document: "
              << (window.focusWidget() != nullptr ? window.focusWidget()->objectName().toStdString() : std::string("none"))
              << ", active window " << (QApplication::activeWindow() == &window ? "yes" : "no") << "\n";
    CHECK(process_events_until([&] { return window.focusWidget() == parts.filter; }));
    window.activateWindow();
    CHECK(process_events_until([&] { return QApplication::focusWidget() == parts.filter; }));
    key(Qt::Key_Tab);  // Sort
    key(Qt::Key_Tab);  // its direction
    key(Qt::Key_Tab);  // the List and Grid pair
    key(Qt::Key_Tab);
    CHECK(QApplication::focusWidget() == parts.list && parts.list->currentRow() == 0);
    CHECK(parts.list->item(0)->data(kRecentPathRole).toString() == kept_path);

    // Nothing matches the filter: the placeholder is no Tab stop.
    parts.filter->setFocus(Qt::OtherFocusReason);
    parts.filter->setText(QStringLiteral("zzz-no-such-file"));
    QApplication::processEvents();
    for (int stop = 0; stop < 4; ++stop) {  // Sort, its direction, the pair, then past the list
      key(Qt::Key_Tab);
    }
    CHECK(QApplication::focusWidget() != parts.list);
    CHECK(!window.panels_hidden());
  }
}

std::vector<patchy::test::TestCase> start_panel_grid_tests() {
  return {
      {"ui_recent_thumbnails_picture_jpeg_tiffs_and_deep_jpegs",
       ui_recent_thumbnails_picture_jpeg_tiffs_and_deep_jpegs},
      {"ui_recent_thumbnails_file_that_does_not_open_gets_no_marker",
       ui_recent_thumbnails_file_that_does_not_open_gets_no_marker},
      {"ui_recent_thumbnails_network_files_are_pictured_in_the_background",
       ui_recent_thumbnails_network_files_are_pictured_in_the_background},
      {"ui_recent_thumbnails_unreachable_network_server_holds_nothing_up",
       ui_recent_thumbnails_unreachable_network_server_holds_nothing_up},
      {"ui_preferences_network_home_screen_thumbnails_saves_the_choice",
       ui_preferences_network_home_screen_thumbnails_saves_the_choice},
      {"ui_recent_thumbnails_picture_reported_jpeg_tiffs_if_available",
       ui_recent_thumbnails_picture_reported_jpeg_tiffs_if_available},
      {"ui_recent_thumbnails_opened_svg_keeps_its_drawing",
       ui_recent_thumbnails_opened_svg_keeps_its_drawing},
#ifdef PATCHY_HAVE_QT_PDF
      {"ui_recent_thumbnails_opened_pdf_keeps_its_page_one",
       ui_recent_thumbnails_opened_pdf_keeps_its_page_one},
#endif
      {"ui_start_panel_recent_grid_shows_transparency_as_a_checkerboard",
       ui_start_panel_recent_grid_shows_transparency_as_a_checkerboard},
      {"ui_start_panel_recent_list_then_grid_keeps_the_pictures",
       ui_start_panel_recent_list_then_grid_keeps_the_pictures},
      {"ui_start_panel_recent_list_deletes_the_pictures_at_quit",
       ui_start_panel_recent_list_deletes_the_pictures_at_quit},
      {"ui_start_panel_recent_list_keeps_the_pictures_when_preferences_says_so",
       ui_start_panel_recent_list_keeps_the_pictures_when_preferences_says_so},
      {"ui_preferences_keep_home_screen_thumbnails_saves_the_choice",
       ui_preferences_keep_home_screen_thumbnails_saves_the_choice},
      {"ui_start_panel_clear_button_asks_before_clearing",
       ui_start_panel_clear_button_asks_before_clearing},
      {"ui_home_screen_arrow_keys_and_enter_open_recent_files",
       ui_home_screen_arrow_keys_and_enter_open_recent_files},
      {"ui_recent_thumbnails_picture_every_kind_patchy_opens", ui_recent_thumbnails_picture_every_kind_patchy_opens},
      {"ui_recent_thumbnails_use_the_preview_a_file_carries", ui_recent_thumbnails_use_the_preview_a_file_carries},
      {"ui_recent_thumbnails_camera_raw_and_refused_tiff_use_local_fixtures",
       ui_recent_thumbnails_camera_raw_and_refused_tiff_use_local_fixtures},
      {"ui_recent_thumbnails_damaged_files_get_a_marker_and_no_retry",
       ui_recent_thumbnails_damaged_files_get_a_marker_and_no_retry},
      {"ui_recent_thumbnails_caps_refuse_a_file_before_it_is_decoded",
       ui_recent_thumbnails_caps_refuse_a_file_before_it_is_decoded},
      {"ui_recent_thumbnails_quick_pictures_come_before_slow_ones",
       ui_recent_thumbnails_quick_pictures_come_before_slow_ones},
      {"ui_recent_thumbnails_new_kinds_read_unicode_paths", ui_recent_thumbnails_new_kinds_read_unicode_paths},
      {"ui_start_panel_recent_files_open_in_grid_by_default", ui_start_panel_recent_files_open_in_grid_by_default},
      {"ui_start_panel_grid_does_no_thumbnail_work_before_its_first_paint",
       ui_start_panel_grid_does_no_thumbnail_work_before_its_first_paint},
      {"ui_recent_thumbnails_folder_stays_inside_an_isolated_settings_folder",
       ui_recent_thumbnails_folder_stays_inside_an_isolated_settings_folder},
      {"ui_start_panel_recent_section_grows_with_a_large_window",
       ui_start_panel_recent_section_grows_with_a_large_window},
      {"ui_start_panel_recent_section_is_only_as_large_as_few_entries_need",
       ui_start_panel_recent_section_is_only_as_large_as_few_entries_need},
      {"ui_start_panel_recent_section_fits_a_small_window", ui_start_panel_recent_section_fits_a_small_window},
      {"ui_start_panel_tagline_takes_one_line_and_wraps_when_narrow",
       ui_start_panel_tagline_takes_one_line_and_wraps_when_narrow},
      {"ui_start_panel_buttons_beside_header_or_under_it", ui_start_panel_buttons_beside_header_or_under_it},
      {"ui_home_screen_keeps_a_minimum_width", ui_home_screen_keeps_a_minimum_width},
      {"ui_home_screen_hides_the_panels_until_a_document_opens",
       ui_home_screen_hides_the_panels_until_a_document_opens},
      {"ui_home_screen_tab_moves_focus_between_its_controls", ui_home_screen_tab_moves_focus_between_its_controls},
      {"ui_start_panel_view_buttons_and_new_show_focus_only_when_focused",
       ui_start_panel_view_buttons_and_new_show_focus_only_when_focused},
      {"ui_recent_thumbnails_cache_reads_and_writes_unicode_paths",
       ui_recent_thumbnails_cache_reads_and_writes_unicode_paths},
      {"ui_recent_thumbnails_skip_network_missing_and_unreadable_files",
       ui_recent_thumbnails_skip_network_missing_and_unreadable_files},
      {"ui_start_panel_recent_grid_view_toggles_and_persists", ui_start_panel_recent_grid_view_toggles_and_persists},
      {"ui_start_panel_recent_grid_filter_menu_and_remove", ui_start_panel_recent_grid_filter_menu_and_remove},
      {"ui_start_panel_recent_grid_click_and_enter_open_files", ui_start_panel_recent_grid_click_and_enter_open_files},
      {"ui_start_panel_recent_grid_stores_the_opened_documents_picture",
       ui_start_panel_recent_grid_stores_the_opened_documents_picture},
      {"ui_start_panel_recent_grid_network_files_and_no_picture_reasons",
       ui_start_panel_recent_grid_network_files_and_no_picture_reasons},
  };
}
