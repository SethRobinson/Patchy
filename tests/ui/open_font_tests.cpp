// Open font downloads (GitHub issue 844, docs/open-fonts.md): the built-in list, the downloader and
// its failures, the store, the Download Fonts window, the Missing Fonts dialog's offer, and the P
// mark in the font picker. Every download comes from files on disk or a server in this process.
#include "core/layer_metadata.hpp"
#include "font_index_writer.hpp"
#include "ocr_page_fixture.hpp"
#include "ocr_test_support.hpp"
#include "scripting_test_support.hpp"
#include "test_fonts.hpp"
#include "test_harness.hpp"
#include "ui/app_settings.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/font_matcher.hpp"
#include "ui/font_family_filters.hpp"
#include "ui/font_picker.hpp"
#include "ui/font_replacement_memory.hpp"
#include "ui/main_window.hpp"
#include "ui/open_font_catalog.hpp"
#include "ui/open_font_download.hpp"
#include "ui/open_font_download_dialog.hpp"
#include "ui/open_font_install.hpp"
#include "ui/missing_fonts_dialog.hpp"
#include "ui/open_font_index.hpp"
#include "ui/qt_paths.hpp"
#include "ui/user_fonts.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"
#include "unicode_path_names.hpp"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QCryptographicHash>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QFontComboBox>
#include <QFontDatabase>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QHostAddress>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QListWidget>
#include <QPainter>
#include <QPushButton>
#include <QScopeGuard>
#include <QRegion>
#include <QSet>
#include <QStatusBar>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTest>
#include <QTextEdit>
#include <QTimer>
#include <QUrl>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace patchy::test::ui;
using patchy::ui::MainWindow;
using patchy::ui::MainWindowTestAccess;
using patchy::ui::open_fonts::CatalogFamily;
using patchy::ui::open_fonts::DownloadFailure;
using patchy::ui::open_fonts::DownloadState;
using patchy::ui::open_fonts::FontDownloader;
namespace open_fonts = patchy::ui::open_fonts;
namespace user_fonts = patchy::ui::user_fonts;

QByteArray read_file(const QString& path) {
  QFile file(path);
  CHECK(file.open(QIODevice::ReadOnly));
  return file.readAll();
}

void write_file(const QString& path, const QByteArray& bytes) {
  CHECK(QDir().mkpath(QFileInfo(path).absolutePath()));
  QFile file(path);
  CHECK(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size());
}

// A fixture font under a family name of its own, so no other test of the process can have
// registered it. Both names have the same length: the name table keeps its offsets.
QByteArray renamed_font(const char* fixture, const QString& family, const QString& new_family) {
  CHECK(family.size() == new_family.size());
  auto bytes = read_file(QStringLiteral(PATCHY_SOURCE_DIR "/third_party/fonts-web/") + QString::fromLatin1(fixture));
  const auto wide = [](const QString& text) {
    QByteArray out;
    for (const auto ch : text) {
      out.append('\0');
      out.append(static_cast<char>(ch.unicode()));
    }
    return out;
  };
  bytes.replace(wide(family), wide(new_family));
  bytes.replace(family.toLatin1(), new_family.toLatin1());
  return bytes;
}

QByteArray lobster_as(const char* name) {
  return renamed_font("lobster/Lobster-Regular.ttf", QStringLiteral("Lobster"), QString::fromLatin1(name));
}
QByteArray caveat_as(const char* name, bool bold) {
  return renamed_font(bold ? "caveat/Caveat-Bold.ttf" : "caveat/Caveat-Regular.ttf", QStringLiteral("Caveat"),
                      QString::fromLatin1(name));
}

// Serves files from a folder and describes them the way the built-in list does.
struct FontServer {
  QTemporaryDir root;

  patchy::ui::DownloadableModelFile file(const QString& name, const QByteArray& bytes) {
    const auto path = root.filePath(name);
    write_file(path, bytes);
    return {name, QUrl::fromLocalFile(path), bytes.size(),
            QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()};
  }

  CatalogFamily family(const char* name, const char* folder, const std::vector<QByteArray>& fonts,
                       open_fonts::License license = open_fonts::License::ofl) {
    CatalogFamily result;
    result.family = QString::fromLatin1(name);
    result.folder = QString::fromLatin1(folder);
    result.license = license;
    result.license_file =
        file(QStringLiteral("OFL.txt"), QByteArrayLiteral("Copyright the test.\nSIL OPEN FONT LICENSE\n"));
    for (std::size_t i = 0; i < fonts.size(); ++i) {
      result.fonts.push_back(file(QStringLiteral("%1-%2.ttf").arg(result.folder).arg(i), fonts[i]));
    }
    return result;
  }
};

void wait_for(FontDownloader& downloader) {
  QEventLoop loop;
  QTimer::singleShot(60000, &loop, &QEventLoop::quit);
  downloader.finished = [&loop] { loop.quit(); };
  if (downloader.running()) {
    loop.exec();
  }
  downloader.finished = {};
  CHECK(!downloader.running());
}

QString font_folder(const char* folder) { return user_fonts::open_font_folder_path(QString::fromUtf8(folder)); }

QStringList folder_files(const char* folder) {
  return QDir(font_folder(folder)).entryList(QDir::Files | QDir::Hidden, QDir::Name);
}

bool listed(const char* family) { return QFontDatabase::families().contains(QString::fromLatin1(family)); }

struct CatalogReset {
  ~CatalogReset() { open_fonts::set_catalog_for_testing({}); }
};

template <typename T>
T& child(QWidget& parent, const QString& name) {
  auto* found = parent.findChild<T*>(name);
  CHECK(found != nullptr);
  return *found;
}
template <typename T>
T& child(QWidget& parent, const char* name, int row) {
  return child<T>(parent, QString::fromLatin1(name) + QString::number(row));
}

bool wait_until(const std::function<bool()>& done, int limit_ms = 30000) {
  QElapsedTimer clock;
  clock.start();
  while (!done() && clock.elapsed() < limit_ms) {
    process_events_for(15);
  }
  return done();
}

// The built-in list: safe to turn into paths and addresses, and found by the names documents use.
void ui_open_font_catalog_finds_families_by_name() {
  const auto& families = open_fonts::catalog();
  CHECK(families.size() > 1900U);
  QSet<QString> folders;
  for (const auto& family : families) {
    CHECK(!family.family.isEmpty() && !family.fonts.empty() && family.font_bytes() > 0);
    CHECK(!folders.contains(family.folder));
    folders.insert(family.folder);
    auto files = family.fonts;
    files.push_back(family.license_file);
    for (const auto& file : files) {
      CHECK(file.url.scheme() == QStringLiteral("https") && file.url.isValid());
      CHECK(!file.name.contains(QLatin1Char('/')) && !file.name.contains(QLatin1Char('\\')) &&
            !file.name.startsWith(QLatin1Char('.')));
      CHECK(file.size > 0 && file.sha256_hex.size() == 64);
    }
  }
  const auto found = [](const char* name) {
    const auto* family = open_fonts::find_family(QString::fromUtf8(name));
    return family == nullptr ? QString() : family->family;
  };
  CHECK(found("Montserrat") == QStringLiteral("Montserrat"));
  CHECK(found("montserrat") == QStringLiteral("Montserrat"));
  CHECK(found("Montserrat-SemiBoldItalic") == QStringLiteral("Montserrat"));
  CHECK(found("Open Sans Semibold") == QStringLiteral("Open Sans"));
  CHECK(found("OpenSans-Bold") == QStringLiteral("Open Sans"));
  // A family of its own is never taken for a face of a shorter one.
  CHECK(found("Roboto Condensed") == QStringLiteral("Roboto Condensed"));
  CHECK(found("Tinos") == QStringLiteral("Tinos") && found("Arimo") == QStringLiteral("Arimo"));
  CHECK(found("Arial").isEmpty() && found("Helvetica Neue").isEmpty() && found("").isEmpty() &&
        found("Bold").isEmpty());
  // The brackets of a variable font's file name are encoded in its address, at both hosts.
  const auto* inter = open_fonts::find_family(QStringLiteral("Inter"));
  CHECK(inter != nullptr && inter->license == open_fonts::License::ofl);
  if (inter != nullptr) {
    const auto& font = inter->fonts.front();
    CHECK(font.name.contains(QLatin1Char('[')));
    const auto encoded = font.url.toEncoded();
    CHECK(encoded.startsWith("https://raw.githubusercontent.com/google/fonts/") &&
          encoded.contains("/ofl/inter/Inter"));
    CHECK(!encoded.contains(' '));
    CHECK(font.fallback_urls.size() == 1U && font.fallback_urls.front().toString().startsWith(
                                                 QStringLiteral("https://cdn.jsdelivr.net/gh/google/fonts@")));
  }
}

// Bad lines drop the family they belong to and nothing else.
void ui_open_font_catalog_skips_unusable_entries() {
  const QByteArray hash(64, 'a');
  const auto family = [&hash](const QByteArray& name, const QByteArray& license, const QByteArray& folder) {
    return QByteArray("F\t" + name + "\t" + license + "\t" + folder + "\tOFL.txt\t10\t" + hash + "\t\tOther " + name +
                      "\n");
  };
  const auto font = [&hash](const QByteArray& name) { return QByteArray("f\t" + name + "\t20\t" + hash + "\n"); };
  const QByteArray text = "# note\ncommit\tabc\n" + family("Good", "ofl", "ofl/good") + font("Good-Regular.ttf") +
                          font("Good-Bold.ttf") + family("No Fonts", "ofl", "ofl/nofonts") +
                          family("Odd License", "xyz", "ofl/odd") + font("Odd.ttf") +
                          family("Escapes", "ofl", "ofl/escapes") + font("../Escapes.ttf") + "f\tshort\n" +
                          family("Last", "apache", "apache/last") + font("Last.ttf");
  const auto parsed = open_fonts::parse_catalog(text);
  CHECK(parsed.size() == 2U);
  if (parsed.size() == 2U) {
    CHECK(parsed[0].family == QStringLiteral("Good") && parsed[0].fonts.size() == 2U && parsed[0].font_bytes() == 40);
    CHECK(parsed[0].other_names == QStringList{QStringLiteral("Other Good")});
    CHECK(parsed[1].family == QStringLiteral("Last") && parsed[1].license == open_fonts::License::apache &&
          parsed[1].folder == QStringLiteral("last"));
  }
  CHECK(open_fonts::parse_catalog({}).empty());
}

QStringList stand_in_names(const char* name) {
  QStringList names;
  for (const auto& stand_in : open_fonts::stand_ins(QString::fromUtf8(name))) {
    names.push_back(stand_in.family);
  }
  return names;
}

// The built-in stand-ins: every one can be downloaded, none is offered for a font the list itself
// has, and the names documents use reach them.
void ui_open_font_stand_ins_are_in_the_catalog() {
  QFile file(QStringLiteral(":/open-fonts/stand-ins.tsv"));
  CHECK(!open_fonts::stand_ins(QStringLiteral("Helvetica")).empty());  // registers the resource
  CHECK(file.open(QIODevice::ReadOnly));
  const auto entries = open_fonts::parse_stand_ins(file.readAll());
  CHECK(entries.size() > 6000U);
  QSet<QString> seen;
  std::size_t known_only = 0;
  for (const auto& [name, families] : entries) {
    CHECK(!seen.contains(name));
    seen.insert(name);
    CHECK(families.size() <= 3U);
    // A name alone: FontMatch knows the font, with nothing close to offer.
    if (families.empty()) {
      ++known_only;
      CHECK(open_fonts::font_match_knows(name));
    }
    int last = 0;
    for (const auto& stand_in : families) {
      const auto* family = open_fonts::find_family(stand_in.family);
      CHECK(family != nullptr && family->family == stand_in.family);
      CHECK(stand_in.closeness >= last && stand_in.closeness <= 75);
      last = stand_in.closeness;
    }
  }
  CHECK(stand_in_names("Trajan").first() == QStringLiteral("Castoro Titling"));
  CHECK(stand_in_names("Cooper Black").first() == QStringLiteral("Caprasimo"));
  CHECK(stand_in_names("Comic Sans MS").first() == QStringLiteral("Comic Relief"));
  // Face words and the marks of a maker or a format.
  CHECK(stand_in_names("Trajan-Bold").first() == stand_in_names("Trajan").first());
  CHECK(stand_in_names("TrajanPro-Regular") == stand_in_names("Trajan"));
  CHECK(!stand_in_names("HelveticaNeueLTStd-Bd").isEmpty());
  // A face that is a design of its own keeps its own.
  CHECK(stand_in_names("Arial Black").first() == QStringLiteral("Archivo Black") &&
        stand_in_names("Arial").first() == QStringLiteral("Arimo"));
  for (const auto* name : {"PatchyDefinitelyMissingFont123456", "Wingdings", "Webdings", "Std", ""}) {
    CHECK(stand_in_names(name).isEmpty());
  }
  CHECK(known_only > 3000U && known_only < entries.size() / 2 + 500U);
  CHECK(open_fonts::font_match_knows(QStringLiteral("Trajan")));
  CHECK(!open_fonts::font_match_knows(QStringLiteral("PatchyDefinitelyMissingFont123456")));
}

void ui_open_font_stand_ins_skip_unusable_lines() {
  const auto parsed = open_fonts::parse_stand_ins(
      "# note\nTesta Sans\tOne\t12\tTwo\t30\nNothing\nBad\tOne\tx\n\tOne\t5\nHalf\tOne\t7\tTwo\n");
  // "Nothing" alone is a known name with nothing close; "Bad" has pairs, none usable.
  CHECK(parsed.size() == 3U);
  if (parsed.size() == 3U) {
    CHECK(parsed[0].first == QStringLiteral("Testa Sans") && parsed[0].second.size() == 2U &&
          parsed[0].second[1].family == QStringLiteral("Two") && parsed[0].second[1].closeness == 30);
    CHECK(parsed[1].first == QStringLiteral("Nothing") && parsed[1].second.empty());
    CHECK(parsed[2].first == QStringLiteral("Half") && parsed[2].second.size() == 1U);
  }
  // A known name never hides the stand-ins of a shorter form of it.
  open_fonts::set_stand_ins_for_testing("Testa\tOne\t12\nTesta Std\nAlone\n");
  const auto reset = qScopeGuard([] { open_fonts::set_stand_ins_for_testing({}); });
  CHECK(stand_in_names("Testa Std") == QStringList{QStringLiteral("One")});
  CHECK(open_fonts::font_match_knows(QStringLiteral("Alone-Bold")) && stand_in_names("Alone").isEmpty());
  CHECK(!open_fonts::font_match_knows(QStringLiteral("Elsewhere")));
}

// One family failing never stops the others, says why, keeps nothing, and can be tried again.
void ui_open_font_download_reports_each_failure_and_goes_on() {
  FontServer server;
  const auto good = server.family("Xaveat", "xaveat", {caveat_as("Xaveat", false), caveat_as("Xaveat", true)});
  const auto late_bytes = lobster_as("Xobster");
  const auto gone = server.family("Xobster", "xobster", {late_bytes});
  const auto gone_path = gone.fonts.front().url.toLocalFile();
  CHECK(QFile::remove(gone_path));
  const auto damaged = server.family("Damaged", "damaged", {QByteArray(500, 'a')});
  write_file(damaged.fonts.front().url.toLocalFile(), QByteArray(500, 'b'));
  const auto longer = server.family("Longer", "longer", {QByteArray(500, 'a')});
  write_file(longer.fonts.front().url.toLocalFile(), QByteArray(5000, 'a'));
  const auto junk = server.family("Junk", "junk", {QByteArray(700, 'j')});

  {
    FontDownloader downloader({gone, damaged, longer, junk, good});
    int changes = 0;
    downloader.changed = [&changes](std::size_t) { ++changes; };
    downloader.start();
    CHECK(downloader.running());
    wait_for(downloader);
    const auto& results = downloader.downloads();
    CHECK(results[0].state == DownloadState::failed && results[0].failure == DownloadFailure::unavailable);
    CHECK(results[1].state == DownloadState::failed && results[1].failure == DownloadFailure::damaged);
    CHECK(results[2].state == DownloadState::failed && results[2].failure == DownloadFailure::damaged);
    CHECK(results[3].state == DownloadState::failed && results[3].failure == DownloadFailure::not_loaded);
    CHECK(results[4].state == DownloadState::added && results[4].families.contains(QStringLiteral("Xaveat")));
    CHECK(changes >= 10);
    CHECK(listed("Xaveat") && !listed("Xobster"));
    CHECK(user_fonts::is_patchy_only_family(QStringLiteral("Xaveat")) &&
          !user_fonts::is_patchy_only_family(QStringLiteral("Xobster")));

    // The added family has its fonts, its license text and its record together.
    CHECK(folder_files("xaveat") ==
          (QStringList{QStringLiteral("OFL.txt"), QStringLiteral("patchy-font.json"), QStringLiteral("xaveat-0.ttf"),
                       QStringLiteral("xaveat-1.ttf")}));
    const auto record = user_fonts::read_open_font_record(font_folder("xaveat"));
    CHECK(record.has_value() && record->family == QStringLiteral("Xaveat") &&
          record->license_id == QStringLiteral("ofl") && record->license_file == QStringLiteral("OFL.txt") &&
          record->font_files.size() == 2);
    for (const auto* folder : {"xobster", "damaged", "junk"}) {
      CHECK(!user_fonts::read_open_font_record(font_folder(folder)).has_value());
    }

    // Try again: only the failed ones run, and the one whose file is there now is added.
    write_file(gone_path, late_bytes);
    downloader.start({}, true);
    wait_for(downloader);
    CHECK(results[0].state == DownloadState::added && listed("Xobster"));
    CHECK(results[1].state == DownloadState::failed && results[4].state == DownloadState::added);
  }
  // Nothing of a failed family stays once the downloader is gone; the added ones do.
  for (const auto* folder : {"damaged", "longer", "junk"}) {
    CHECK(!QFileInfo::exists(font_folder(folder)));
  }
  CHECK(folder_files("xaveat").size() == 4 && folder_files("xobster").size() == 3);

  // Downloading an added family once more finds every file in place and changes nothing.
  FontDownloader again({good});
  again.start();
  wait_for(again);
  CHECK(again.downloads()[0].state == DownloadState::added && again.downloads()[0].families.isEmpty());
}

// No connection: the first family says so after its tries, and the rest do not wait through theirs.
void ui_open_font_download_without_a_connection_fails_once() {
  FontServer server;
  auto first = server.family("Offline One", "offline1", {QByteArray(100, 'a')});
  auto second = server.family("Offline Two", "offline2", {QByteArray(100, 'b')});
  // A server that hangs up on every connection. (A closed port is no substitute: a host that drops
  // packets to it leaves each try waiting for its timeout.)
  QTcpServer hangs_up;
  int connections = 0;
  QObject::connect(&hangs_up, &QTcpServer::newConnection, &hangs_up, [&] {
    while (auto* socket = hangs_up.nextPendingConnection()) {
      ++connections;
      socket->abort();
      socket->deleteLater();
    }
  });
  CHECK(hangs_up.listen(QHostAddress::LocalHost));
  for (auto* family : {&first, &second}) {
    family->license_file.url = QUrl(QStringLiteral("http://127.0.0.1:%1/OFL.txt").arg(hangs_up.serverPort()));
  }
  FontDownloader downloader({first, second});
  bool second_tried = false;
  downloader.changed = [&](std::size_t index) {
    second_tried = second_tried || (index == 1 && downloader.downloads()[1].state == DownloadState::downloading);
  };
  downloader.start();
  wait_for(downloader);
  for (const auto& result : downloader.downloads()) {
    CHECK(result.state == DownloadState::failed && result.failure == DownloadFailure::connection);
    CHECK(!result.error.isEmpty());
  }
  CHECK(connections >= 1 && !second_tried);
}

// Cancel keeps what was added, marks the rest, and leaves nothing half-done on disk.
void ui_open_font_download_cancel_keeps_finished_families() {
  FontServer server;
  const auto first = server.family(
      "Xswald", "xswald",
      {renamed_font("oswald/Oswald-Regular.ttf", QStringLiteral("Oswald"), QStringLiteral("Xswald"))});
  const auto second = server.family("Never", "never", {QByteArray(100, 'n')});
  const auto third = server.family("Nor This", "northis", {QByteArray(100, 'm')});
  {
    FontDownloader downloader({first, second, third});
    downloader.changed = [&downloader](std::size_t index) {
      if (index == 1 && downloader.downloads()[1].state == DownloadState::downloading) {
        QTimer::singleShot(0, &downloader, [&downloader] { downloader.cancel(); });
      }
    };
    downloader.start();
    wait_for(downloader);
    CHECK(downloader.downloads()[0].state == DownloadState::added);
    CHECK(downloader.downloads()[1].state != DownloadState::added);
    CHECK(downloader.downloads()[2].state == DownloadState::cancelled);
  }
  CHECK(listed("Xswald"));
  CHECK(!QFileInfo::exists(font_folder("never")) && !QFileInfo::exists(font_folder("northis")));
  // One file of a family loads and the next does not: the family failed, but the first font is in
  // use now, so its file stays until Patchy closes.
  const auto half = server.family("Habster", "habster", {lobster_as("Habster"), QByteArray(100, 'h')});
  {
    FontDownloader downloader({half});
    downloader.start();
    wait_for(downloader);
    CHECK(downloader.downloads()[0].failure == DownloadFailure::not_loaded);
  }
  CHECK(listed("Habster") && QFileInfo::exists(font_folder("habster") + QStringLiteral("/habster-0.ttf")));
  // Destroying a running downloader is safe.
  {
    FontDownloader abandoned({second});
    abandoned.start();
  }
  process_events_for(100);
}

// Remove Added Fonts covers downloaded families: their fonts, license and record go at the next
// launch. A folder without a record (a download Patchy never finished) is never registered.
void ui_open_font_store_removes_and_restores_whole_families() {
  // A store of its own inside the process's: fonts it registers must outlive the test (docs/fonts.md).
  const auto previous = qgetenv("PATCHY_USER_FONTS_DIR");
  const auto store = user_fonts::user_fonts_directory() + QStringLiteral("/removal-test");
  qputenv("PATCHY_USER_FONTS_DIR", store.toUtf8());
  const auto restore_env = qScopeGuard([&previous] { qputenv("PATCHY_USER_FONTS_DIR", previous); });
  const auto in = [](const char* folder, const char* name) {
    return font_folder(folder) + QLatin1Char('/') + QString::fromUtf8(name);
  };
  // Folder and file names outside any code page. Qt's offscreen platform on Windows opens fonts by
  // an 8-bit path and cannot register one from there, so the registered family has them only on a
  // real platform (PATCHY_UI_TEST_PLATFORM=windows).
#ifdef Q_OS_WIN
  const bool registers_unicode_paths = QGuiApplication::platformName() != QStringLiteral("offscreen");
#else
  const bool registers_unicode_paths = true;
#endif
  const std::string unicode_folder(reinterpret_cast<const char*>(patchy::test::kUnicodeDirName.data()),
                                   patchy::test::kUnicodeDirName.size());
  const auto unicode_file =
      std::string(reinterpret_cast<const char*>(patchy::test::kUnicodePathStems[0].data()),
                  patchy::test::kUnicodePathStems[0].size()) +
      ".ttf";
  const char* const kept = registers_unicode_paths ? unicode_folder.c_str() : "kept";
  const char* const kept_file = registers_unicode_paths ? unicode_file.c_str() : "kept.ttf";
  const auto unicode_going = unicode_folder + " going";
  const char* const going = unicode_going.c_str();
  const char* const going_file = unicode_file.c_str();
  const auto record = [](const QByteArray& file) {
    return QByteArray("{\"family\":\"T\",\"license\":\"ofl\",\"licenseFile\":\"OFL.txt\",\"files\":[\"" + file +
                      "\"]}");
  };
  CHECK(font_folder(kept).startsWith(store));
  const auto kept_font =
      renamed_font("pacifico/Pacifico-Regular.ttf", QStringLiteral("Pacifico"), QStringLiteral("Xacifico"));
  write_file(in(kept, kept_file), kept_font);
  write_file(in(kept, "OFL.txt"), "license");
  write_file(in(kept, "patchy-font.json"), record(kept_file));
  write_file(in("unfinished", "part.ttf"), renamed_font("montserrat/Montserrat-Regular.ttf",
                                                        QStringLiteral("Montserrat"), QStringLiteral("Xontserrat")));
  // The same from a download that ended days ago with Patchy: nobody is filling that folder.
  write_file(in("abandoned", "part.ttf"), QByteArray(50, 'p'));
  write_file(in("abandoned", "OFL.txt"), "license");
  write_file(in("abandoned", "other.ttf.Ab12Cd"), QByteArray(20, 'o'));
  std::filesystem::last_write_time(patchy::ui::to_filesystem_path(font_folder("abandoned")),
                                   std::filesystem::file_time_type::clock::now() - std::chrono::hours(72));
  // A record that names a path outside its folder is no record.
  write_file(in("escapes", "patchy-font.json"), record("../kept/kept.ttf"));
  CHECK(!user_fonts::read_open_font_record(font_folder("escapes")).has_value());

  user_fonts::restore_user_fonts_at_startup();
  CHECK(listed("Xacifico") && !listed("Xontserrat"));
  CHECK(QFileInfo::exists(in("unfinished", "part.ttf")) && !QFileInfo::exists(font_folder("abandoned")));
  CHECK(user_fonts::is_patchy_only_family(QStringLiteral("xacifico")));

  write_file(in(going, going_file), QByteArray(50, 'g'));
  write_file(in(going, "OFL.txt"), "license");
  write_file(in(going, "patchy-font.json"), record(going_file));
  user_fonts::clear_user_font_store();
  CHECK(QFileInfo::exists(in(going, going_file)));  // only marked while Patchy runs
  // Adding the kept font again takes its family off the list.
  QTemporaryDir dropped;
  const auto again = dropped.filePath(QStringLiteral("again.ttf"));
  write_file(again, kept_font);
  CHECK(user_fonts::add_user_fonts({again}).duplicate_count == 1);
  user_fonts::restore_user_fonts_at_startup();
  CHECK(!QFileInfo::exists(font_folder(going)));
  CHECK(QFileInfo::exists(in(kept, kept_file)) &&
        user_fonts::read_open_font_record(font_folder(kept)).has_value());
}

// The window from offer to summary: nothing is fetched before its button, a license opens, a
// failure can be tried again, and an added font offers the system's installer.
void ui_open_font_dialog_downloads_and_sums_up() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  FontServer server;
  const auto added = server.family("Yobster", "yobster", {lobster_as("Yobster")});
  const auto pair = server.family("Yaveat", "yaveat", {caveat_as("Yaveat", false), caveat_as("Yaveat", true)},
                                  open_fonts::License::apache);
  const auto gone = server.family("Gone Sans", "gonesans", {QByteArray(300, 'g')}, open_fonts::License::ufl);
  CHECK(QFile::remove(gone.fonts.front().url.toLocalFile()));
  const auto skipped = server.family("Skipped", "skipped", {QByteArray(300, 's')});
  QList<QUrl> opened;
  bool opens = true;
  patchy::ui::set_open_font_link_opener_for_testing([&opened, &opens](const QUrl& url) {
    opened.push_back(url);
    return opens;
  });
  const auto reset = qScopeGuard([] { patchy::ui::set_open_font_link_opener_for_testing({}); });

  int seen = 0;
  when_dialog_visible(
      QStringLiteral("openFontDownloadDialog"),
      [&](QDialog& dialog) {
        ++seen;
        auto& download = child<QPushButton>(dialog, QStringLiteral("openFontDownloadButton"));
        auto& close = child<QPushButton>(dialog, QStringLiteral("openFontCloseButton"));
        auto& summary = child<QLabel>(dialog, QStringLiteral("openFontSummaryLabel"));
        const auto status = [&dialog](int row) { return child<QLabel>(dialog, "openFontStatus", row).text(); };
        CHECK(download.text() == QStringLiteral("Download Fonts") && close.text() == QStringLiteral("Cancel"));
        CHECK(child<QLabel>(dialog, "openFontReason", 0).text() == QStringLiteral("Used in this document"));
        CHECK(child<QPushButton>(dialog, "openFontLicense", 0).text() == QStringLiteral("OFL"));
        CHECK(child<QPushButton>(dialog, "openFontLicense", 1).text() == QStringLiteral("Apache"));
        CHECK(child<QPushButton>(dialog, "openFontLicense", 2).text() == QStringLiteral("UFL"));
        child<QCheckBox>(dialog, "openFontPick", 3).setChecked(false);
        CHECK(download.isEnabled() && summary.text().startsWith(QStringLiteral("Download size:")));
        save_widget_artifact("ui_open_font_dialog_offer", dialog);
        process_events_for(60);
        CHECK(!QFileInfo::exists(font_folder("yobster")));
        download.click();
        CHECK(close.text() == QStringLiteral("Cancel") && !download.isEnabled());
        CHECK(download.text() == QStringLiteral("Download Fonts"));
        CHECK(summary.text() == QStringLiteral("Fonts added to Patchy: 0 of 3."));
        CHECK(wait_until([&close] { return close.text() == QStringLiteral("Close"); }));
        CHECK(status(0) == QStringLiteral("Added to Patchy") && status(1) == QStringLiteral("Added to Patchy"));
        CHECK(status(2) == QStringLiteral("The font is not at its address right now.") && status(3).isEmpty());
        CHECK(summary.text() == QStringLiteral("Fonts added to Patchy: 2. Not downloaded: 1."));
        CHECK(download.text() == QStringLiteral("Try Again") && download.isVisible() && download.isEnabled());
        save_widget_artifact("ui_open_font_dialog_summary", dialog);

        // The license saved with an added font opens; a font that was not added has only its address.
        child<QPushButton>(dialog, "openFontLicense", 0).click();
        child<QPushButton>(dialog, "openFontLicense", 3).click();
        // One file opens itself, a family of several opens its folder.
        auto& install = child<QPushButton>(dialog, "openFontInstall", 0);
        CHECK(install.isVisible() && !child<QPushButton>(dialog, "openFontInstall", 2).isVisible());
        install.click();
        child<QPushButton>(dialog, "openFontInstall", 1).click();
        CHECK(install.accessibleName() == QStringLiteral("Yobster: Install for All Apps..."));
        // A system without a program for the file says so, with the path.
        opens = false;
        install.click();
        CHECK(summary.text().startsWith(QStringLiteral("This computer could not open ")) &&
              summary.text().contains(QStringLiteral("yobster-0.ttf")));
        opens = true;
        opened.removeLast();

        write_file(gone.fonts.front().url.toLocalFile(), QByteArray(300, 'g'));
        download.click();
        CHECK(wait_until([&status] { return status(2) == QStringLiteral("This computer could not load the font."); }));
        CHECK(status(3).isEmpty());
        CHECK(wait_until([&close] { return close.text() == QStringLiteral("Close"); }));
        close.click();
      });
  const auto count = patchy::ui::run_open_font_download_dialog(
      nullptr, {{added, QStringLiteral("Used in this document")},
                {pair, QStringLiteral("Stands in for Testa Sans (same character widths)")},
                {gone, QString()},
                {skipped, QString()}});
  CHECK(seen == 1 && count == 2);
  CHECK(opened.size() == 4);
  if (opened.size() == 4) {
    CHECK(opened[0] == QUrl::fromLocalFile(font_folder("yobster") + QStringLiteral("/OFL.txt")));
    CHECK(opened[1] == skipped.license_file.url);
    CHECK(opened[2] == QUrl::fromLocalFile(font_folder("yobster") + QStringLiteral("/yobster-0.ttf")));
    CHECK(opened[3] == QUrl::fromLocalFile(font_folder("yaveat")));
  }
}

// What a test's "system" got: the files in its scratch font folder, the entries registered and
// how often the other programs were told. No test reaches the real font folder or registry.
struct ScratchFontInstall {
  QTemporaryDir root;
  QString folder;
  QStringList registered;  // titles, in order
  QStringList taken_titles;
  QString refuse_file;  // a file name register_file refuses
  int announced{0};

  explicit ScratchFontInstall(const QString& folder_name = QStringLiteral("fonts")) {
    CHECK(root.isValid());
    folder = root.filePath(folder_name);
    open_fonts::FontInstallTarget target;
    target.folder = folder;
    target.entry_taken = [this](const QString&, const QString& title) { return taken_titles.contains(title); };
    target.register_file = [this](const QString& path, const QString& title) {
      if (!refuse_file.isEmpty() && QFileInfo(path).fileName() == refuse_file) {
        return QStringLiteral("refused by the test");
      }
      registered.push_back(title);
      return QString();
    };
    target.announce = [this] { ++announced; };
    open_fonts::set_font_install_target_for_testing(std::move(target));
  }
  ~ScratchFontInstall() { open_fonts::set_font_install_target_for_testing(std::nullopt); }
  ScratchFontInstall(const ScratchFontInstall&) = delete;
  ScratchFontInstall& operator=(const ScratchFontInstall&) = delete;

  [[nodiscard]] QString path(const QString& name) const { return folder + QLatin1Char('/') + name; }
  [[nodiscard]] QStringList files() const { return QDir(folder).entryList(QDir::Files | QDir::Hidden, QDir::Name); }
};

// "Also install for all apps" (docs/open-fonts.md): a downloaded family is copied, unchanged, into
// the user's font folder only when the run asked for it, a font that is there is never replaced,
// and afterwards the family is no longer marked as Patchy's alone.
void ui_open_font_install_copies_a_family_for_other_programs() {
  // The font folder's name is outside every code page (tests/unicode_path_names.hpp).
  const auto unicode_folder = QString::fromUtf8(reinterpret_cast<const char*>(patchy::test::kUnicodeDirName.data()),
                                                static_cast<qsizetype>(patchy::test::kUnicodeDirName.size()));
  ScratchFontInstall system(unicode_folder);
  FontServer server;
  const auto in_store = [](const CatalogFamily& family, std::size_t index) {
    return read_file(user_fonts::open_font_folder_path(family.folder) + QLatin1Char('/') + family.fonts[index].name);
  };

  // Not asked for: the family is Patchy's alone and the font folder is not even made.
  {
    const auto plain = server.family("Bobster", "bobster", {lobster_as("Bobster")});
    FontDownloader downloader({plain});
    downloader.start();
    wait_for(downloader);
    CHECK(downloader.downloads()[0].state == DownloadState::added);
    CHECK(downloader.downloads()[0].install.state == open_fonts::InstallState::none);
    CHECK(!QFileInfo::exists(system.folder) && system.registered.isEmpty() && system.announced == 0);
    CHECK(user_fonts::is_patchy_only_family(QStringLiteral("Bobster")));
  }

  // Asked for: every file of both families, byte for byte, one entry each, the others told once.
  const auto single = server.family("Dobster", "dobster", {lobster_as("Dobster")});
  const auto pair = server.family("Baveat", "baveat", {caveat_as("Baveat", false), caveat_as("Baveat", true)});
  {
    FontDownloader downloader({single, pair});
    downloader.set_install_for_all_apps(true);
    downloader.start();
    wait_for(downloader);
    for (const auto& download : downloader.downloads()) {
      CHECK(download.state == DownloadState::added);
      CHECK(download.install.state == open_fonts::InstallState::installed && download.install.error.isEmpty());
    }
    CHECK(system.files() == QStringList({QStringLiteral("baveat-0.ttf"), QStringLiteral("baveat-1.ttf"),
                                         QStringLiteral("dobster-0.ttf")}));
    CHECK(read_file(system.path(QStringLiteral("dobster-0.ttf"))) == in_store(single, 0));
    CHECK(read_file(system.path(QStringLiteral("baveat-1.ttf"))) == in_store(pair, 1));
    // The path reaches the disk as UTF-16, not through a code page.
    CHECK(std::filesystem::is_regular_file(patchy::ui::to_filesystem_path(system.path(QStringLiteral("dobster-0.ttf")))));
    CHECK(system.registered.size() == 3 && system.announced == 1);
    if (system.registered.size() == 3) {
      CHECK(system.registered[0].startsWith(QStringLiteral("Dobster")) &&
            system.registered[0].endsWith(QStringLiteral(" (TrueType)")));
      CHECK(system.registered[1].startsWith(QStringLiteral("Baveat")) && system.registered[1] != system.registered[2]);
    }
    CHECK(!user_fonts::is_patchy_only_family(QStringLiteral("Dobster")));
    CHECK(!user_fonts::is_patchy_only_family(QStringLiteral("Baveat")));
    // A system that now lists the installed copy too still shows the family once.
    CHECK(QFontDatabase::addApplicationFont(system.path(QStringLiteral("dobster-0.ttf"))) >= 0 ||
          QGuiApplication::platformName() == QStringLiteral("offscreen"));
    CHECK(QFontDatabase::families().count(QStringLiteral("Dobster")) == 1);
  }

  // Once more: the same bytes are there, so nothing is copied and nobody is told again.
  {
    FontDownloader downloader({single});
    downloader.set_install_for_all_apps(true);
    downloader.start();
    wait_for(downloader);
    CHECK(downloader.downloads()[0].state == DownloadState::added);
    CHECK(downloader.downloads()[0].install.state == open_fonts::InstallState::already_installed);
    CHECK(system.files().size() == 3 && system.announced == 1);
  }

  // A different font under one of the family's file names stays as it is, and the family's other
  // file is not copied either.
  {
    const auto taken = server.family("Daveat", "daveat", {caveat_as("Daveat", false), caveat_as("Daveat", true)});
    const QByteArray somebody_elses("another font of the user's own");
    write_file(system.path(QStringLiteral("daveat-1.ttf")), somebody_elses);
    FontDownloader downloader({taken});
    downloader.set_install_for_all_apps(true);
    downloader.start();
    wait_for(downloader);
    const auto& download = downloader.downloads()[0];
    CHECK(download.state == DownloadState::added && download.install.state == open_fonts::InstallState::failed);
    CHECK(download.install.failure == open_fonts::InstallFailure::name_taken);
    CHECK(download.install.error.contains(QStringLiteral("daveat-1.ttf")));
    CHECK(read_file(system.path(QStringLiteral("daveat-1.ttf"))) == somebody_elses);
    CHECK(!QFileInfo::exists(system.path(QStringLiteral("daveat-0.ttf"))));
    CHECK(user_fonts::is_patchy_only_family(QStringLiteral("Daveat")) && system.announced == 1);
    CHECK(QFile::remove(system.path(QStringLiteral("daveat-1.ttf"))));
  }

  // The system's own entry of that name belongs to another file: nothing is copied.
  {
    const auto named = server.family("Fobster", "fobster", {lobster_as("Fobster")});
    FontDownloader downloader({named});
    downloader.set_install_for_all_apps(true);
    system.taken_titles = {QStringLiteral("Fobster (TrueType)"), QStringLiteral("Fobster Regular (TrueType)")};
    downloader.start();
    wait_for(downloader);
    system.taken_titles.clear();
    CHECK(downloader.downloads()[0].install.failure == open_fonts::InstallFailure::name_taken);
    CHECK(!QFileInfo::exists(system.path(QStringLiteral("fobster-0.ttf"))));
  }

  // The system refuses the second file: it goes again, the first one stays installed.
  {
    const auto refused = server.family("Faveat", "faveat", {caveat_as("Faveat", false), caveat_as("Faveat", true)});
    FontDownloader downloader({refused});
    downloader.set_install_for_all_apps(true);
    system.refuse_file = QStringLiteral("faveat-1.ttf");
    downloader.start();
    wait_for(downloader);
    system.refuse_file.clear();
    const auto& download = downloader.downloads()[0];
    CHECK(download.state == DownloadState::added);
    CHECK(download.install.failure == open_fonts::InstallFailure::not_registered &&
          download.install.error == QStringLiteral("refused by the test"));
    CHECK(QFileInfo::exists(system.path(QStringLiteral("faveat-0.ttf"))));
    CHECK(!QFileInfo::exists(system.path(QStringLiteral("faveat-1.ttf"))));
  }

  // No font folder can be made where a file is in the way: the font stays Patchy's alone.
  {
    ScratchFontInstall blocked;
    write_file(blocked.folder, "a file where the folder would be");
    const auto unlucky = server.family("Gobster", "gobster", {lobster_as("Gobster")});
    FontDownloader downloader({unlucky});
    downloader.set_install_for_all_apps(true);
    downloader.start();
    wait_for(downloader);
    const auto& download = downloader.downloads()[0];
    CHECK(download.state == DownloadState::added && listed("Gobster"));
    CHECK(download.install.state == open_fonts::InstallState::failed &&
          download.install.failure == open_fonts::InstallFailure::disk);
    CHECK(blocked.registered.isEmpty() && blocked.announced == 0);
    CHECK(user_fonts::is_patchy_only_family(QStringLiteral("Gobster")));
  }
  // Without a target (the suites' own platform) nothing can be installed at all.
  CHECK(!open_fonts::font_install_target().has_value());
  user_fonts::clear_user_font_store();
}

// The Download Fonts window's "Also install for all apps" box: off until the user ticks it,
// remembered, settled by the first click on Download Fonts, and each row says what became of it.
void ui_open_font_dialog_installs_for_all_apps_when_ticked() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  const auto key = QStringLiteral("openFonts/installForAllApps");
  patchy::ui::app_settings().remove(key);
  const auto forget = qScopeGuard([&key] { patchy::ui::app_settings().remove(key); });
  patchy::ui::set_open_font_link_opener_for_testing([](const QUrl&) { return true; });
  const auto reset = qScopeGuard([] { patchy::ui::set_open_font_link_opener_for_testing({}); });
  FontServer server;
  const auto status = [](QDialog& dialog, int row) { return child<QLabel>(dialog, "openFontStatus", row).text(); };
  const auto finish = [](QDialog& dialog) {
    auto& close = child<QPushButton>(dialog, QStringLiteral("openFontCloseButton"));
    CHECK(wait_until([&close] { return close.text() == QStringLiteral("Close"); }));
  };

  // Where Patchy cannot install, the box is not offered.
  int seen = 0;
  when_dialog_visible(QStringLiteral("openFontDownloadDialog"), [&](QDialog& dialog) {
    ++seen;
    CHECK(child<QCheckBox>(dialog, QStringLiteral("openFontInstallForAllAppsCheck")).isHidden());
    dialog.reject();
  });
  (void)patchy::ui::run_open_font_download_dialog(
      nullptr, {{server.family("Hidden", "hidden", {QByteArray(300, 'h')}), QString()}});

  ScratchFontInstall system;
  const auto wanted = server.family("Mobster", "mobster", {lobster_as("Mobster")});
  const auto taken = server.family("Maveat", "maveat", {caveat_as("Maveat", false)});
  const QByteArray somebody_elses("another font of the user's own");
  write_file(system.path(QStringLiteral("maveat-0.ttf")), somebody_elses);
  when_dialog_visible(QStringLiteral("openFontDownloadDialog"), [&](QDialog& dialog) {
    ++seen;
    auto& box = child<QCheckBox>(dialog, QStringLiteral("openFontInstallForAllAppsCheck"));
    auto& intro = child<QLabel>(dialog, QStringLiteral("openFontIntroLabel"));
    auto& summary = child<QLabel>(dialog, QStringLiteral("openFontSummaryLabel"));
    CHECK(!box.isHidden() && box.isEnabled() && !box.isChecked());
    CHECK(box.text() == QStringLiteral("Also install for all apps") && !box.toolTip().isEmpty());
    CHECK(intro.text().contains(QStringLiteral("added to Patchy only")));
    save_widget_artifact("ui_open_font_dialog_install_box", dialog);
    box.click();
    CHECK(box.isChecked() && patchy::ui::app_settings().value(key).toBool());
    CHECK(intro.text().contains(QStringLiteral("installed for your other programs too")));
    save_widget_artifact("ui_open_font_dialog_install_box_ticked", dialog);
    child<QPushButton>(dialog, QStringLiteral("openFontDownloadButton")).click();
    CHECK(!box.isEnabled() && box.isChecked());
    finish(dialog);
    CHECK(status(dialog, 0) == QStringLiteral("Added to Patchy and installed for all apps"));
    CHECK(status(dialog, 1) ==
          QStringLiteral("Added to Patchy only. A different font file with the same name is already installed."));
    CHECK(child<QLabel>(dialog, "openFontStatus", 1).toolTip().contains(QStringLiteral("maveat-0.ttf")));
    // The system's own installer stays one click away for the font that was not installed.
    CHECK(!child<QPushButton>(dialog, "openFontInstall", 0).isVisible());
    CHECK(child<QPushButton>(dialog, "openFontInstall", 1).isVisible());
    CHECK(summary.text() ==
          QStringLiteral("Fonts added to Patchy: 2. Installed for all apps: 1. Not installed for all apps: 1."));
    save_widget_artifact("ui_open_font_dialog_installed", dialog);
    child<QPushButton>(dialog, QStringLiteral("openFontCloseButton")).click();
  });
  CHECK(patchy::ui::run_open_font_download_dialog(nullptr, {{wanted, QString()}, {taken, QString()}}) == 2);
  CHECK(system.files() == QStringList({QStringLiteral("maveat-0.ttf"), QStringLiteral("mobster-0.ttf")}));
  CHECK(read_file(system.path(QStringLiteral("maveat-0.ttf"))) == somebody_elses);
  CHECK(system.announced == 1 && !user_fonts::is_patchy_only_family(QStringLiteral("Mobster")));

  // The tick is remembered; unticked again, a download installs nothing.
  when_dialog_visible(QStringLiteral("openFontDownloadDialog"), [&](QDialog& dialog) {
    ++seen;
    auto& box = child<QCheckBox>(dialog, QStringLiteral("openFontInstallForAllAppsCheck"));
    CHECK(box.isChecked());
    CHECK(child<QLabel>(dialog, QStringLiteral("openFontIntroLabel"))
              .text()
              .contains(QStringLiteral("installed for your other programs too")));
    box.click();
    CHECK(!box.isChecked() && !patchy::ui::app_settings().value(key, true).toBool());
    child<QPushButton>(dialog, QStringLiteral("openFontDownloadButton")).click();
    finish(dialog);
    CHECK(status(dialog, 0) == QStringLiteral("Added to Patchy"));
    CHECK(child<QPushButton>(dialog, "openFontInstall", 0).isVisible());
    CHECK(child<QLabel>(dialog, QStringLiteral("openFontSummaryLabel")).text() ==
          QStringLiteral("Fonts added to Patchy: 1."));
    child<QPushButton>(dialog, QStringLiteral("openFontCloseButton")).click();
  });
  CHECK(patchy::ui::run_open_font_download_dialog(
            nullptr, {{server.family("Nobster", "nobster", {lobster_as("Nobster")}), QString()}}) == 1);
  CHECK(seen == 3 && system.files().size() == 2 && system.announced == 1);
  CHECK(user_fonts::is_patchy_only_family(QStringLiteral("Nobster")));
  user_fonts::clear_user_font_store();
}

patchy::Layer text_layer_in(patchy::Document& document, const std::string& name, const std::string& family, int top) {
  auto pixels = solid_pixels(118, 36, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0));
  fill_pixel_rect(pixels, QRect(0, 0, 96, 30), QColor(20, 20, 20, 255));
  patchy::Layer layer(document.allocate_layer_id(), name, std::move(pixels));
  layer.set_bounds(patchy::Rect{40, top, 118, 36});
  layer.metadata()[patchy::kLayerMetadataText] = name;
  layer.metadata()[patchy::kLayerMetadataTextFlow] = "point";
  layer.metadata()[patchy::kLayerMetadataTextFont] = family;
  layer.metadata()[patchy::kLayerMetadataTextSize] = "24";
  layer.metadata()[patchy::kLayerMetadataTextColor] = "#202020";
  layer.metadata()[patchy::kLayerMetadataTextRasterStatus] = "psd_raster_preview";
  return layer;
}

// The Missing Fonts dialog offers a missing font the list has and, for one it has not, the
// hand-written substitute; after the download it opens again on what is still missing.
void ui_missing_fonts_dialog_offers_open_fonts() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  SettingsValueRestorer restorer(QStringLiteral("imports/showMissingFontsDialog"));
  patchy::ui::app_settings().setValue(QStringLiteral("imports/showMissingFontsDialog"), true);
  FontServer server;
  const CatalogReset catalog_reset;
  const auto exact = server.family("Zobster", "zobster", {lobster_as("Zobster")});
  // The substitute table pairs Comic Sans MS with Comic Relief.
  const auto stand_in = server.family("Comic Relief", "comicrelief", {QByteArray(90, 'c')});
  const auto unrelated = server.family("Unrelated", "unrelated", {QByteArray(90, 'u')});
  open_fonts::set_catalog_for_testing({exact, stand_in, unrelated});
  const bool comic_missing = !listed("Comic Sans MS") && !listed("Comic Relief");

  patchy::Document document(320, 240, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(320, 240, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  const auto exact_id = document.add_layer(text_layer_in(document, "Exact", "Zobster-Regular", 20)).id();
  document.add_layer(text_layer_in(document, "Comic", "Comic Sans MS", 70));
  document.add_layer(text_layer_in(document, "Unknown", "PatchyDefinitelyMissingFont123456", 120));
  MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Open fonts"));
  QApplication::processEvents();

  int first = 0;
  int download = 0;
  int second = 0;
  QString picked;
  const auto unknown_row = [](QDialog& dialog) {
    int row = 0;
    while (child<QLabel>(dialog, "missingFontName", row).property(patchy::ui::kMissingFontFullNameProperty).toString() !=
           QStringLiteral("PatchyDefinitelyMissingFont123456")) {
      ++row;
    }
    return row;
  };
  const auto reopened = [&](QDialog& dialog) {
    ++second;
    // The choices made before the download are still there.
    const int row = unknown_row(dialog);
    CHECK(!child<QCheckBox>(dialog, "missingFontReplaceCheck", row).isChecked());
    CHECK(child<QFontComboBox>(dialog, "missingFontReplacementCombo", row).currentFont().family() == picked);
    // Opened again: the downloaded font is no longer missing, the others are.
    for (const auto* label : dialog.findChildren<QLabel*>()) {
      CHECK(!label->text().contains(QStringLiteral("Zobster")));
    }
    dialog.reject();
  };
  const auto in_downloads = [&](QDialog& dialog) {
    ++download;
    // Rows follow the Missing Fonts dialog's order (by name): Comic Sans MS, then Zobster.
    const int exact_row = comic_missing ? 1 : 0;
    CHECK(child<QCheckBox>(dialog, "openFontPick", exact_row).text() == QStringLiteral("Zobster"));
    CHECK(child<QLabel>(dialog, "openFontReason", exact_row).text() == QStringLiteral("Used in this document"));
    if (comic_missing) {
      CHECK(child<QLabel>(dialog, "openFontReason", 0).text() ==
            QStringLiteral("Stands in for Comic Sans MS (same character widths)"));
      child<QCheckBox>(dialog, "openFontPick", 0).setChecked(false);
    }
    auto& close = child<QPushButton>(dialog, QStringLiteral("openFontCloseButton"));
    child<QPushButton>(dialog, QStringLiteral("openFontDownloadButton")).click();
    CHECK(wait_until([&close] { return close.text() == QStringLiteral("Close"); }));
    close.click();
  };
  when_dialog_visible(
      QStringLiteral("missingFontsDialog"),
      [&](QDialog& dialog) {
        ++first;
        CHECK(child<QLabel>(dialog, QStringLiteral("missingFontsDownloadLabel")).text() ==
              (comic_missing ? QStringLiteral("Free to download from Google Fonts: Comic Relief, Zobster")
                             : QStringLiteral("Free to download from Google Fonts: Zobster")));
        save_widget_artifact("ui_missing_fonts_dialog_download_offer", dialog);
        const int row = unknown_row(dialog);
        auto& picker = child<QFontComboBox>(dialog, "missingFontReplacementCombo", row);
        picker.setCurrentIndex(picker.currentIndex() == 0 ? 1 : 0);
        Q_EMIT picker.activated(picker.currentIndex());
        picked = picker.currentFont().family();
        child<QCheckBox>(dialog, "missingFontReplaceCheck", row).setChecked(false);
        when_dialog_visible(QStringLiteral("openFontDownloadDialog"), in_downloads);
        child<QPushButton>(dialog, QStringLiteral("missingFontsDownloadButton")).click();
        // The click ran the whole download window and closed this dialog: the next one is new.
        CHECK(!dialog.isVisible());
        when_dialog_visible(QStringLiteral("missingFontsDialog"), reopened);
      });
  auto* action = window.findChild<QAction*>(QStringLiteral("typeResolveMissingFontsAction"));
  CHECK(action != nullptr);
  if (action == nullptr) {
    return;
  }
  action->trigger();
  process_events_for(200);
  CHECK(first == 1 && download == 1 && second == 1);
  CHECK(listed("Zobster"));
  // The layer still names the document's own font, and nothing was rewritten.
  const auto* layer = std::as_const(MainWindowTestAccess::document(window)).find_layer(exact_id);
  CHECK(layer != nullptr && layer->metadata().at(patchy::kLayerMetadataTextFont) == "Zobster-Regular");
}

// A missing font neither list names is looked up among the stand-ins: the closest one is offered, and
// once it is here the dialog suggests it and replaces the font with it.
void ui_missing_fonts_dialog_uses_a_measured_stand_in() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  FontServer server;
  const CatalogReset catalog_reset;
  const auto stand_in = server.family("Qobster", "qobster", {lobster_as("Qobster")});
  open_fonts::set_catalog_for_testing({stand_in});
  open_fonts::set_stand_ins_for_testing("Testa Grotesk LT\tNot In The List\t10\tQobster\t21\n");
  const auto stand_in_reset = qScopeGuard([] { open_fonts::set_stand_ins_for_testing({}); });

  patchy::Document document(320, 240, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(320, 240, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  const auto id = document.add_layer(text_layer_in(document, "Title", "TestaGroteskLTStd-Roman", 40)).id();
  MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Stand-in"));
  QApplication::processEvents();

  bool resolved = false;
  when_dialog_visible(QStringLiteral("missingFontsDialog"), [&](QDialog& dialog) {
    when_dialog_visible(QStringLiteral("openFontDownloadDialog"), [](QDialog& fonts) {
      CHECK(child<QCheckBox>(fonts, "openFontPick", 0).text() == QStringLiteral("Qobster"));
      CHECK(child<QLabel>(fonts, "openFontReason", 0).text() ==
            QStringLiteral("Stands in for TestaGroteskLTStd-Roman (similar design)"));
      auto& close = child<QPushButton>(fonts, QStringLiteral("openFontCloseButton"));
      child<QPushButton>(fonts, QStringLiteral("openFontDownloadButton")).click();
      CHECK(wait_until([&close] { return close.text() == QStringLiteral("Close"); }));
      close.click();
    });
    child<QPushButton>(dialog, QStringLiteral("missingFontsDownloadButton")).click();
    CHECK(!dialog.isVisible());
    when_dialog_visible(QStringLiteral("missingFontsDialog"), [&](QDialog& again) {
      CHECK(again.findChild<QPushButton*>(QStringLiteral("missingFontsDownloadButton")) == nullptr);
      CHECK(child<QLabel>(again, "missingFontSuggestion", 0).text() == QStringLiteral("Qobster (similar design)"));
      CHECK(child<QLabel>(again, "missingFontNoteLabel", 0).text() == QStringLiteral("FontMatch:"));
      resolved = true;
      child<QPushButton>(again, QStringLiteral("missingFontsResolveButton")).click();
    });
  });
  auto* action = window.findChild<QAction*>(QStringLiteral("typeResolveMissingFontsAction"));
  CHECK(action != nullptr);
  if (action == nullptr) {
    return;
  }
  action->trigger();
  process_events_for(300);
  CHECK(resolved);
  const auto* layer = std::as_const(MainWindowTestAccess::document(window)).find_layer(id);
  CHECK(layer != nullptr && layer->metadata().at(patchy::kLayerMetadataTextFont) == "Qobster");
}

// A row FontMatch has no installed stand-in for says what FontMatch knows, so a default font in the
// list never looks like a match: a free font to download, known with nothing close, or unknown.
void ui_missing_fonts_dialog_says_what_font_match_knows() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  FontServer server;
  const CatalogReset catalog_reset;
  open_fonts::set_catalog_for_testing({server.family("Fmbster", "fmbster", {lobster_as("Fmbster")})});
  open_fonts::set_stand_ins_for_testing("Testa Known Face\nTesta Offered Face\tFmbster\t21\n");
  const auto stand_in_reset = qScopeGuard([] { open_fonts::set_stand_ins_for_testing({}); });

  patchy::Document document(320, 240, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(320, 240, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  document.add_layer(text_layer_in(document, "Known", "Testa Known Face", 20));
  document.add_layer(text_layer_in(document, "Offered", "Testa Offered Face", 80));
  document.add_layer(text_layer_in(document, "Unknown", "Testa Unknown Face 844", 140));
  MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("FontMatch"));
  QApplication::processEvents();

  bool seen = false;
  when_dialog_visible(QStringLiteral("missingFontsDialog"), [&](QDialog& dialog) {
    seen = true;
    // Rows by name: Known, Offered, Unknown.
    const auto status = [&dialog](int row) { return child<QLabel>(dialog, "missingFontMatchStatus", row).text(); };
    for (int row = 0; row < 3; ++row) {
      CHECK(child<QLabel>(dialog, "missingFontNoteLabel", row).text() == QStringLiteral("FontMatch:"));
      CHECK(status(row).contains(QStringLiteral("\nStarting on ")));
    }
    CHECK(status(0).startsWith(QStringLiteral("Knows this font, but no free font looks close")));
    CHECK(status(1).startsWith(QStringLiteral("Fmbster looks closest, free to download")));
    CHECK(status(2).startsWith(QStringLiteral("Does not know this font")));
    CHECK(child<QLabel>(dialog, QStringLiteral("missingFontsDownloadLabel")).text().contains(QStringLiteral("Fmbster")));
    save_widget_artifact("ui_missing_fonts_dialog_font_match", dialog);
    dialog.reject();
  });
  auto* action = window.findChild<QAction*>(QStringLiteral("typeResolveMissingFontsAction"));
  CHECK(action != nullptr);
  if (action != nullptr) {
    action->trigger();
  }
  process_events_for(200);
  CHECK(seen && !listed("Fmbster"));
}

// Download and Use: one click downloads the stand-in FontMatch names and the edit goes on in it,
// without the Download Fonts window's own button or a second question.
void ui_missing_font_edit_prompt_downloads_and_uses_a_stand_in() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  const SettingsValueRestorer remembered(QString::fromLatin1(patchy::ui::kMissingFontReplacementsKey));
  FontServer server;
  const CatalogReset catalog_reset;
  open_fonts::set_catalog_for_testing({server.family("Fmtbstr", "fmtbstr", {lobster_as("Fmtbstr")})});
  open_fonts::set_stand_ins_for_testing("Testa Use Face\tFmtbstr\t18\n");
  const auto stand_in_reset = qScopeGuard([] { open_fonts::set_stand_ins_for_testing({}); });
  patchy::Document document(320, 240, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(320, 240, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  const auto id = document.add_layer(text_layer_in(document, "Text", "Testa Use Face", 40)).id();
  MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Download and Use"));
  QApplication::processEvents();
  int asked = 0;
  when_dialog_visible(QStringLiteral("missingTextFontDialog"), [&](QDialog& question) {
    ++asked;
    CHECK(child<QLabel>(question, QStringLiteral("missingTextFontNote0"))
              .text()
              .startsWith(QStringLiteral("FontMatch: Fmtbstr looks closest, free to download\nStarting on ")));
    auto& button = child<QPushButton>(question, QStringLiteral("missingTextFontDownloadButton"));
    CHECK(button.text() == QStringLiteral("Download and Use"));
    // The Download Fonts window opens and closes by itself; a local download can finish between
    // two polls (macOS), so the font arriving is the proof, not a sighting of the window.
    button.click();
  });
  MainWindowTestAccess::edit_text_layer(window, id);
  auto* editor = MainWindowTestAccess::canvas(window)->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(wait_until([&] {
    editor = MainWindowTestAccess::canvas(window)->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
    return editor != nullptr;
  }));
  CHECK(asked == 1);
  CHECK(listed("Fmtbstr"));
  CHECK(find_top_level_dialog(QStringLiteral("openFontDownloadDialog")) == nullptr);
  CHECK(find_top_level_dialog(QStringLiteral("missingTextFontDialog")) == nullptr);
  if (editor != nullptr) {
    editor->insertPlainText(QStringLiteral("x"));
    auto* apply = window.findChild<QAbstractButton*>(QStringLiteral("textApplyButton"));
    CHECK(apply != nullptr);
    if (apply != nullptr) {
      apply->click();
    }
    process_events_for(100);
  }
  const auto* layer = std::as_const(MainWindowTestAccess::document(window)).find_layer(id);
  CHECK(layer != nullptr && layer->metadata().at(patchy::kLayerMetadataTextFont) == "Fmtbstr");
  user_fonts::clear_user_font_store();
}

// Registering a font refills every font combo. With a layer in a missing font selected, the options
// bar's combo took that for a pick and applied another family to the layer.
void ui_adding_a_font_never_edits_the_selected_layer() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  for (const bool raster_preview : {true, false}) {
    patchy::Document document(320, 240, patchy::PixelFormat::rgba8());
    document.add_pixel_layer("Background", solid_pixels(320, 240, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
    auto layer = text_layer_in(document, "Unknown", "PatchyDefinitelyMissingFont123456", 60);
    if (!raster_preview) {
      layer.metadata().erase(patchy::kLayerMetadataTextRasterStatus);
    }
    const auto id = document.add_layer(std::move(layer)).id();
    document.set_active_layer(id);
    MainWindow window;
    show_window(window);
    window.add_document_session(std::move(document), QStringLiteral("Selected"));
    QApplication::processEvents();
    auto* combo = window.findChild<patchy::ui::FontPickerCombo*>(QStringLiteral("textFontCombo"));
    CHECK(combo != nullptr && combo->missing_family() == QStringLiteral("PatchyDefinitelyMissingFont123456"));
    const auto undo_before = MainWindowTestAccess::active_session_undo_depth(window);

    bool asked = false;
    QTimer::singleShot(150, &window, [&asked] {
      if (auto* box = QApplication::activeModalWidget(); box != nullptr) {
        asked = true;
        box->close();
      }
    });
    QTemporaryDir temp;
    const auto path = temp.filePath(QStringLiteral("added.ttf"));
    write_file(path, lobster_as(raster_preview ? "Vobster" : "Wobster"));
    CHECK(user_fonts::add_user_fonts({path}).added_families.size() == 1);
    process_events_for(300);

    CHECK(!asked);
    CHECK(MainWindowTestAccess::active_session_undo_depth(window) == undo_before);
    const auto* kept = std::as_const(MainWindowTestAccess::document(window)).find_layer(id);
    CHECK(kept != nullptr &&
          kept->metadata().at(patchy::kLayerMetadataTextFont) == "PatchyDefinitelyMissingFont123456");
    CHECK(combo != nullptr && combo->missing_family() == QStringLiteral("PatchyDefinitelyMissingFont123456"));
  }
}

// The real hosts, only when asked for (PATCHY_OPEN_FONT_LIVE=1): a variable font whose name has
// brackets, a family whose license comes from its own project, and the second host alone.
void ui_open_font_download_live() {
  if (qEnvironmentVariableIntValue("PATCHY_OPEN_FONT_LIVE") != 1) {
    patchy::test::skip("set PATCHY_OPEN_FONT_LIVE=1 to download from the real hosts");
  }
  std::vector<CatalogFamily> families;
  for (const auto* name : {"Inter", "Tinos", "Lobster"}) {
    const auto* family = open_fonts::find_family(QString::fromLatin1(name));
    CHECK(family != nullptr);
    if (family != nullptr) {
      families.push_back(*family);
    }
  }
  CHECK(families.size() == 3U);
  for (auto& font : families.back().fonts) {
    font.url = QUrl(QStringLiteral("https://raw.githubusercontent.com/google/fonts/no-such-commit/x.ttf"));
  }
  FontDownloader downloader(std::move(families));
  downloader.start();
  wait_for(downloader);
  for (const auto& result : downloader.downloads()) {
    std::printf("%s: %s\n", qPrintable(result.family.family),
                result.error.isEmpty() ? "added" : qPrintable(result.error));
    CHECK(result.state == DownloadState::added);
    CHECK(QFileInfo(user_fonts::open_font_folder_path(result.family.folder) + QLatin1Char('/') +
                    result.family.license_file.name)
              .size() == result.family.license_file.size);
  }
}

// The picker marks the fonts only Patchy has.
void ui_font_picker_marks_fonts_only_patchy_has() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  const auto system_family = patchy::test::visual_test_font().family();
  const auto only_here = QStringLiteral("Wbril Fatface");
  QTemporaryDir temp;
  const auto path = temp.filePath(QStringLiteral("Wbril.ttf"));
  write_file(path, renamed_font("abril_fatface/AbrilFatface-Regular.ttf", QStringLiteral("Abril"),
                                QStringLiteral("Wbril")));
  const auto result = user_fonts::add_user_fonts({path});
  CHECK(result.added_families.contains(only_here));
  CHECK(user_fonts::is_patchy_only_family(only_here) && !user_fonts::is_patchy_only_family(system_family));
  patchy::ui::FontPickerCombo combo;
  combo.resize(220, 28);
  combo.show();
  QApplication::processEvents();
  combo.setCurrentFont(QFont(only_here));
  combo.showPopup();
  process_events_for(80);
  QWidget* popup = nullptr;
  for (auto* widget : QApplication::topLevelWidgets()) {
    if (widget->objectName() == QLatin1String(patchy::ui::kFontPickerPopupObjectName) && widget->isVisible()) {
      popup = widget;
    }
  }
  CHECK(popup != nullptr);
  if (popup != nullptr) {
    auto* const list = popup->findChild<QListView*>(QStringLiteral("textFontPickerList"));
    CHECK(list != nullptr);
    int marked = 0;
    int plain = 0;
    for (int row = 0; row < list->model()->rowCount(); ++row) {
      const auto index = list->model()->index(row, 0);
      const auto family = index.data(Qt::DisplayRole).toString();
      const bool only = index.data(patchy::ui::kFontPickerPatchyOnlyRole).toBool();
      marked += family == only_here && only ? 1 : 0;
      plain += family == system_family && !only ? 1 : 0;
    }
    CHECK(marked >= 1 && plain >= 1);
    save_widget_artifact("ui_font_picker_patchy_only_mark", *popup);
  }
  combo.hidePopup();
  user_fonts::clear_user_font_store();
}

// A fixture font drawn into an index style under another family's name, as the index maker does:
// four times the index's size, averaged down.
patchy::test::IndexStyle index_style_of(const char* fixture, const char* family) {
  const auto id = QFontDatabase::addApplicationFont(QStringLiteral(PATCHY_SOURCE_DIR "/third_party/fonts-web/") +
                                                    QString::fromLatin1(fixture));
  CHECK(id >= 0);
  QFont font(QFontDatabase::applicationFontFamilies(id).value(0));
  font.setPixelSize(96);
  font.setHintingPreference(QFont::PreferNoHinting);
  patchy::test::IndexStyle style;
  style.family = family;
  style.name = "Regular";
  const QFontMetricsF metrics(font);
  for (int i = 0; i < 95; ++i) {
    auto& letter = style.letters[static_cast<std::size_t>(i)];
    const QString text(QChar(32 + i));
    letter.advance = static_cast<std::int16_t>(std::lround(metrics.horizontalAdvance(text) * 1000.0 / 96.0));
    QImage image(480, 384, QImage::Format_Grayscale8);
    image.fill(0);
    {
      QPainter painter(&image);
      painter.setRenderHint(QPainter::TextAntialiasing);
      painter.setFont(font);
      painter.setPen(Qt::white);
      painter.drawText(QPointF(192, 192), text);  // the pen at 48, 48 index pixels
    }
    const auto value = [&image](int x, int y) {
      int sum = 0;
      for (int dy = 0; dy < 4; ++dy) {
        for (int dx = 0; dx < 4; ++dx) {
          sum += image.constScanLine(y * 4 + dy)[x * 4 + dx];
        }
      }
      return static_cast<std::uint8_t>(std::lround(sum / 16.0 / 17.0));
    };
    QRect ink;
    QRect picture;
    for (int y = 0; y < image.height(); ++y) {
      for (int x = 0; x < image.width(); ++x) {
        if (image.constScanLine(y)[x] >= 128) {
          ink |= QRect(x, y, 1, 1);
        }
        if (y % 4 == 0 && x % 4 == 0 && value(x / 4, y / 4) > 0) {
          picture |= QRect(x / 4, y / 4, 1, 1);
        }
      }
    }
    if (ink.isEmpty() || picture.isEmpty()) {
      continue;
    }
    letter.ink = {static_cast<std::int16_t>(ink.left() - 192), static_cast<std::int16_t>(ink.top() - 192),
                  static_cast<std::int16_t>(ink.right() + 1 - 192), static_cast<std::int16_t>(ink.bottom() + 1 - 192)};
    letter.left = static_cast<std::int8_t>(picture.left() - 48);
    letter.top = static_cast<std::int8_t>(picture.top() - 48);
    letter.width = static_cast<std::uint8_t>(picture.width());
    letter.height = static_cast<std::uint8_t>(picture.height());
    for (int y = picture.top(); y <= picture.bottom(); ++y) {
      for (int x = picture.left(); x <= picture.right(); ++x) {
        letter.values.push_back(value(x, y));
      }
    }
  }
  return style;
}

// Two blocks: "Kobster" is drawn from Lobster, the others from designs nothing like it.
QByteArray small_index() {
  static const QByteArray bytes = [] {
    const auto file = patchy::test::font_index_file(
        {patchy::test::font_index_block({index_style_of("oswald/Oswald-Regular.ttf", "Zswald"),
                                         index_style_of("lobster/Lobster-Regular.ttf", "Kobster")}),
         patchy::test::font_index_block({index_style_of("liberation/LiberationMono-Regular.ttf", "Zono"),
                                         index_style_of("caveat/Caveat-Regular.ttf", "Zaveat")})},
        4);
    return QByteArray(reinterpret_cast<const char*>(file.data()), static_cast<qsizetype>(file.size()));
  }();
  return bytes;
}

QFont lobster(int pixel_size) {
  QFont font(QStringLiteral("Lobster"));
  font.setPixelSize(pixel_size);
  return font;
}

QImage lobster_line(const QString& text, int pixel_size) {
  const auto font = lobster(pixel_size);
  const QFontMetrics metrics(font);
  QImage image(metrics.horizontalAdvance(text) + pixel_size, metrics.height() + 20, QImage::Format_RGBA8888);
  image.fill(QColor(240, 230, 200));
  QPainter painter(&image);
  painter.setRenderHint(QPainter::TextAntialiasing);
  painter.setFont(font);
  painter.setPen(QColor(90, 20, 20));
  painter.drawText(pixel_size / 2, 10 + metrics.ascent(), text);
  return image;
}

void ui_open_font_index_ranks_fonts_that_are_not_installed() {
  const auto index = patchy::ui::OpenFontIndex::from_bytes(small_index());
  CHECK(index != nullptr && index->header().styles == 4);
  std::atomic<bool> cancel{false};
  patchy::ui::FontMatchRequest request;
  request.text = QStringLiteral("  Fresh   Bakery ");
  for (const int size : {24, 60}) {
    request.selection = lobster_line(QStringLiteral("Fresh Bakery"), size);
    std::atomic<int> calls{0};
    const auto found = index->match(request, cancel, [&calls](int, int) { ++calls; });
    CHECK(found.error.isEmpty() && found.candidates.size() == 4U && found.faces_tried == 4 && calls == 4);
    const auto& best = found.candidates.front();
    CHECK(best.family == QStringLiteral("Kobster") && best.style == QStringLiteral("Regular") && best.is_open_font());
    CHECK(best.cost < 0.06 && found.candidates[1].cost > best.cost * 3.0);
    CHECK(std::abs(best.pixel_size - size) <= std::max(2.0, size * 0.08));
    const auto drawn = index->draw(found.candidates, request.text, 50);
    CHECK(drawn.size() == 4U && std::all_of(drawn.begin(), drawn.end(),
                                            [](const auto& ink) { return ink.has_value() && ink->height == 50; }));
  }
  // An installed style is compared from its own font instead, however its style is written.
  request.faces = {{QStringLiteral("kobster"), QStringLiteral("Normal")}, {QStringLiteral("Zono"), QStringLiteral("Bold")}};
  auto found = index->match(request, cancel);
  CHECK(found.candidates.size() == 3U && found.candidates.front().family != QStringLiteral("Kobster"));
  request.faces.clear();
  request.open_families = QStringList{QStringLiteral("ZONO")};
  found = index->match(request, cancel);
  CHECK(found.candidates.size() == 1U && found.candidates.front().family == QStringLiteral("Zono"));
  request.open_families.reset();

  // Merged with the installed fonts' ranking: the closest first, whichever it comes from.
  patchy::ui::FontMatchOutcome installed;
  installed.candidates.resize(2);
  installed.candidates[0].family = QStringLiteral("Near");
  installed.candidates[1].family = QStringLiteral("Far");
  installed.candidates[1].cost = 9.0;
  installed.faces_tried = 2;
  const auto merged = patchy::ui::merge_font_matches(installed, index->match(request, cancel), 3);
  CHECK(merged.candidates.size() == 3U && merged.faces_tried == 6);
  CHECK(merged.candidates[0].family == QStringLiteral("Near") && merged.candidates[1].family == QStringLiteral("Kobster"));

  // Google Fonts never push the best installed fonts out, and the order stays by closeness.
  installed.candidates.resize(4);
  for (std::size_t i = 0; i < 4; ++i) {
    installed.candidates[i].family = QStringLiteral("Far %1").arg(i);
    installed.candidates[i].cost = 9.0 + static_cast<double>(i);
  }
  const auto crowded = patchy::ui::merge_font_matches(installed, index->match(request, cancel), 4, 2);
  CHECK(crowded.candidates.size() == 4U && crowded.candidates[0].family == QStringLiteral("Kobster") &&
        crowded.candidates[1].is_open_font() && crowded.candidates[2].family == QStringLiteral("Far 0") &&
        crowded.candidates[3].family == QStringLiteral("Far 1"));
  CHECK(patchy::ui::merge_font_matches(installed, index->match(request, cancel), 4).candidates[3].is_open_font());

  // A family that draws no letters is never ranked (docs/font-matching.md, "Fonts left out"): here
  // its pictures are Lobster's, the closest of all, and it is still not offered.
  {
    const auto file = patchy::test::font_index_file(
        {patchy::test::font_index_block({index_style_of("lobster/Lobster-Regular.ttf", "Redacted Script"),
                                         index_style_of("oswald/Oswald-Regular.ttf", "Zswald")})},
        2);
    const auto with_placeholder = patchy::ui::OpenFontIndex::from_bytes(
        QByteArray(reinterpret_cast<const char*>(file.data()), static_cast<qsizetype>(file.size())));
    CHECK(with_placeholder != nullptr && with_placeholder->header().styles == 2);
    if (with_placeholder != nullptr) {
      const auto ranked = with_placeholder->match(request, cancel);
      CHECK(ranked.error.isEmpty() && ranked.faces_tried == 1 && ranked.candidates.size() == 1U);
      CHECK(!ranked.candidates.empty() && ranked.candidates.front().family == QStringLiteral("Zswald"));
    }
  }

  // Curly quotes are searched with the straight ones.
  request.text = QStringLiteral("\u201cFresh\u2019s\u201d");
  CHECK(index->match(request, cancel).faces_tried == 4);
  // Letters the index has no pictures of are no error: the installed fonts' result stands.
  request.text = QStringLiteral("Fr\u00e9sh");
  found = index->match(request, cancel);
  CHECK(found.error.isEmpty() && found.candidates.empty() && found.faces_tried == 0);
  request.text = QStringLiteral("Fresh Bakery");
  cancel = true;
  CHECK(index->match(request, cancel).cancelled);
  cancel = false;

  QString error;
  CHECK(patchy::ui::OpenFontIndex::from_bytes(small_index().chopped(1), &error) == nullptr && !error.isEmpty());
  auto damaged = small_index();
  damaged[static_cast<qsizetype>(index->header().blocks[1].offset)] = 'x';
  const auto broken = patchy::ui::OpenFontIndex::from_bytes(damaged);
  CHECK(broken != nullptr);
  CHECK(!broken->match(request, cancel).error.isEmpty());
}

void set_index_folder(const QString& folder) {
#ifdef Q_OS_WIN
  // qputenv goes through the ANSI code page.
  CHECK(_wputenv_s(L"PATCHY_FONT_INDEX_DIR", reinterpret_cast<const wchar_t*>(folder.utf16())) == 0);
#else
  if (folder.isEmpty()) {
    qunsetenv("PATCHY_FONT_INDEX_DIR");
  } else {
    qputenv("PATCHY_FONT_INDEX_DIR", folder.toUtf8());
  }
#endif
}

// Serves the small index and one catalog family for it; the index is stored in a folder of its own.
struct IndexSetup {
  FontServer server;
  QTemporaryDir store;
  CatalogReset catalog;
  SettingsGroupRestorer settings{QStringLiteral("fontMatch")};

  // `delivered` is the name the served font file gives itself, `folder` where the family is kept:
  // a family one test downloaded stays registered for the whole run, and is left out of the
  // results as one that is here already, so a second test that downloads names both anew.
  explicit IndexSetup(const char* delivered = "Hobster", const char* folder = "kobster") {
    set_index_folder(store.path() + QLatin1Char('/') +
                     QString::fromUtf8(patchy::test::utf8_string(patchy::test::kUnicodeDirName)));
    patchy::ui::set_open_font_index_files_for_testing(
        {server.file(QStringLiteral("index.bin"), small_index()),
         server.file(QStringLiteral("index-licenses.txt"), QByteArrayLiteral("The licenses.\n"))});
    // The font names itself otherwise than the catalog, as some do.
    open_fonts::set_catalog_for_testing({server.family("Kobster", folder, {lobster_as(delivered)})});
  }
  ~IndexSetup() {
    (void)patchy::ui::delete_open_font_index(nullptr);
    patchy::ui::set_open_font_index_files_for_testing({});
    set_index_folder(QString());
  }
};

// A document with one picture on it, `line` of it selected.
void open_line(MainWindow& window, const QImage& picture, const QRect& line) {
  show_window(window);
  MainWindowTestAccess::create_document(window, picture.width() + 40, picture.height() + 40);
  add_ocr_scan_layer(window, picture, QPoint(20, 20));
  auto* canvas = MainWindowTestAccess::canvas(window);
  CHECK(canvas != nullptr);
  auto snapshot = canvas->capture_selection_snapshot();
  snapshot.selection = QRegion(line.translated(20, 20).adjusted(-8, -8, 8, 8));
  snapshot.display_region = snapshot.selection;
  snapshot.mask_bounds = QRect();
  snapshot.mask_alpha = QImage();
  canvas->apply_selection_snapshot(snapshot);
  QApplication::processEvents();
}

void open_lobster_line(MainWindow& window) {
  patchy::test::ui::OcrTestPage page(480, 120);
  const QRect ink = page.draw(QStringLiteral("Fresh Bakery"), 20, 20, lobster(60));
  open_line(window, page.image, ink);
}

QListWidgetItem* row_of(QListWidget& list, const QString& family) {
  for (int row = 0; row < list.count(); ++row) {
    if (list.item(row)->text().startsWith(family)) {
      return list.item(row);
    }
  }
  return nullptr;
}

// The whole way: the list is downloaded once, its fonts appear in the results, the picked one is
// downloaded and becomes the Type tool's font, and the list can be deleted again.
void ui_find_matching_font_searches_google_fonts() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  (void)small_index();
  IndexSetup setup;
  QList<QUrl> opened;
  patchy::ui::set_open_font_link_opener_for_testing([&opened](const QUrl& url) {
    opened.push_back(url);
    return true;
  });
  const auto reset = qScopeGuard([] { patchy::ui::set_open_font_link_opener_for_testing({}); });
  MainWindow window;
  open_lobster_line(window);
  CHECK(!listed("Hobster"));
  auto* action = window.findChild<QAction*>(QStringLiteral("typeFindMatchingFontAction"));
  CHECK(action != nullptr);

  int seen = 0;
  int offers = 0;
  when_dialog_visible(QStringLiteral("findMatchingFontDialog"), [&](QDialog& dialog) {
    ++seen;
    auto& check = child<QCheckBox>(dialog, QStringLiteral("findMatchingFontGoogleFontsCheck"));
    auto& button = child<QPushButton>(dialog, QStringLiteral("findMatchingFontGoogleFontsButton"));
    auto& note = child<QLabel>(dialog, QStringLiteral("findMatchingFontGoogleFontsNote"));
    auto& status = child<QLabel>(dialog, QStringLiteral("findMatchingFontStatusLabel"));
    auto& list = child<QListWidget>(dialog, QStringLiteral("findMatchingFontResultList"));
    auto& use = child<QPushButton>(dialog, QStringLiteral("findMatchingFontUseButton"));
    CHECK(!check.isEnabled() && !check.isChecked() && button.text().startsWith(QStringLiteral("Also Search Google Fonts")));
    CHECK(note.text().contains(QStringLiteral("downloaded once")));
    save_widget_artifact("ui_find_matching_font_google_fonts_offer", dialog);

    // Without its licenses the list does not count; the next download completes it.
    const auto licenses = patchy::ui::open_font_index_files().back().url.toLocalFile();
    CHECK(QFile::rename(licenses, licenses + QStringLiteral(".away")));
    button.click();
    CHECK(!check.isEnabled() && !status.text().isEmpty() && !patchy::ui::open_font_index_present());
    CHECK(patchy::ui::OpenFontIndex::load() != nullptr);
    CHECK(QFile::rename(licenses + QStringLiteral(".away"), licenses));
    CHECK(patchy::ui::delete_open_font_index(nullptr));
    // A list that cannot be fetched leaves everything as it was.
    const auto served = patchy::ui::open_font_index_files().front().url.toLocalFile();
    CHECK(QFile::rename(served, served + QStringLiteral(".away")));
    button.click();
    CHECK(!check.isEnabled() && !status.text().isEmpty() && !patchy::ui::open_font_index_present());
    CHECK(QFile::rename(served + QStringLiteral(".away"), served));
    button.click();
    CHECK(check.isEnabled() && check.isChecked() && patchy::ui::open_font_index_present());
    CHECK(button.text() == QStringLiteral("Delete List"));
    Q_EMIT note.linkActivated(patchy::ui::open_font_index_license_url().toString());

    auto& text = child<QLineEdit>(dialog, QStringLiteral("findMatchingFontTextEdit"));
    text.setText(QStringLiteral("Fresh Bakery"));
    // Enter searches, once.
    int searches = 0;
    const auto counting = QObject::connect(list.model(), &QAbstractItemModel::modelReset, &dialog, [&searches] { ++searches; });
    QTest::keyClick(&text, Qt::Key_Return);
    CHECK(searches == 1 && list.count() > 0);
    QObject::disconnect(counting);
    auto* open_row = row_of(list, QStringLiteral("Kobster"));
    CHECK(open_row != nullptr);
    const auto tag = [](const QListWidgetItem* item) { return item->data(Qt::AccessibleTextRole).toString(); };
    CHECK(tag(open_row).endsWith(QStringLiteral(", Download")) && !open_row->icon().isNull());
    // Lobster itself, or a copy another test registered under a name of its own: listed once.
    CHECK(list.row(open_row) > 0 && tag(list.item(0)).endsWith(QStringLiteral(", Installed")));
    list.setCurrentItem(open_row);
    CHECK(use.text() == QStringLiteral("Download and Use Font..."));
    process_events_for(30);
    save_widget_artifact("ui_find_matching_font_google_fonts_results", dialog);
    // Declined, the results stay.
    when_dialog_visible(QStringLiteral("openFontDownloadDialog"), [&](QDialog& offer) {
      ++offers;
      offer.reject();
    });
    // Enter on a result is Use Font.
    list.setFocus();
    QTest::keyClick(&list, Qt::Key_Return);
    CHECK(dialog.isVisible() && list.count() > 0 && !listed("Hobster"));
    when_dialog_visible(QStringLiteral("openFontDownloadDialog"), [&](QDialog& offer) {
      ++offers;
      auto& close = child<QPushButton>(offer, QStringLiteral("openFontCloseButton"));
      child<QPushButton>(offer, QStringLiteral("openFontDownloadButton")).click();
      CHECK(wait_until([&close] { return close.text() == QStringLiteral("Close"); }));
      close.click();
    });
    use.click();
  });
  action->trigger();
  CHECK(seen == 1 && offers == 2);
  CHECK(listed("Hobster") && user_fonts::is_patchy_only_family(QStringLiteral("Hobster")));
  CHECK(child<QFontComboBox>(window, QStringLiteral("textFontCombo")).currentFont().family() ==
        QStringLiteral("Hobster"));
  CHECK(window.statusBar()->currentMessage().contains(QStringLiteral("Hobster")));
  CHECK(opened.size() == 1 && opened.front().isLocalFile());

  // It is not offered again, and the list can go.
  when_dialog_visible(QStringLiteral("findMatchingFontDialog"), [&](QDialog& dialog) {
    ++seen;
    child<QLineEdit>(dialog, QStringLiteral("findMatchingFontTextEdit")).setText(QStringLiteral("Fresh Bakery"));
    child<QPushButton>(dialog, QStringLiteral("findMatchingFontFindButton")).click();
    // Here under its own name now, so the list's copy is left out.
    auto& list = child<QListWidget>(dialog, QStringLiteral("findMatchingFontResultList"));
    CHECK(list.count() > 0 && row_of(list, QStringLiteral("Kobster")) == nullptr);
    child<QPushButton>(dialog, QStringLiteral("findMatchingFontGoogleFontsButton")).click();
    CHECK(!patchy::ui::open_font_index_present());
    CHECK(!child<QCheckBox>(dialog, QStringLiteral("findMatchingFontGoogleFontsCheck")).isEnabled());
    dialog.reject();
  });
  action->trigger();
  CHECK(seen == 2 && offers == 2);
  CHECK(!QFileInfo::exists(patchy::ui::open_font_index_folder()));
  user_fonts::clear_user_font_store();
}

// Create Text Layer on a Download row makes its layer only in the downloaded font. A Download
// Fonts window that is closed, and a download that fails, leave the results up and the document
// as it was: no layer in any other font. After a download that worked the layer is there, in
// that font, with the dialog's text.
void ui_find_matching_font_create_text_layer_waits_for_the_download() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  (void)small_index();
  IndexSetup setup("Pobster", "pobster");
  patchy::ui::set_open_font_link_opener_for_testing([](const QUrl&) { return true; });
  const auto reset = qScopeGuard([] { patchy::ui::set_open_font_link_opener_for_testing({}); });
  MainWindow window;
  open_lobster_line(window);
  CHECK(!listed("Pobster"));
  auto* action = window.findChild<QAction*>(QStringLiteral("typeFindMatchingFontAction"));
  CHECK(action != nullptr);
  const auto& document = std::as_const(MainWindowTestAccess::document(window));
  const auto layers_before = document.layers().size();
  const auto undo_before = MainWindowTestAccess::active_session_undo_depth(window);
  const auto unchanged = [&] {
    return document.layers().size() == layers_before &&
           MainWindowTestAccess::active_session_undo_depth(window) == undo_before &&
           MainWindowTestAccess::canvas(window)->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) == nullptr;
  };

  int seen = 0;
  int offers = 0;
  when_dialog_visible(QStringLiteral("findMatchingFontDialog"), [&](QDialog& dialog) {
    ++seen;
    child<QPushButton>(dialog, QStringLiteral("findMatchingFontGoogleFontsButton")).click();
    auto& check = child<QCheckBox>(dialog, QStringLiteral("findMatchingFontGoogleFontsCheck"));
    CHECK(check.isEnabled() && check.isChecked());
    child<QLineEdit>(dialog, QStringLiteral("findMatchingFontTextEdit")).setText(QStringLiteral("Fresh Bakery"));
    child<QPushButton>(dialog, QStringLiteral("findMatchingFontFindButton")).click();
    auto& list = child<QListWidget>(dialog, QStringLiteral("findMatchingFontResultList"));
    CHECK(wait_until([&list] { return list.count() > 0; }));
    auto* open_row = row_of(list, QStringLiteral("Kobster"));
    CHECK(open_row != nullptr);
    list.setCurrentItem(open_row);
    auto& create = child<QPushButton>(dialog, QStringLiteral("findMatchingFontCreateLayerButton"));
    CHECK(create.isEnabled() && create.text() == QStringLiteral("Download and Create Text Layer..."));

    // The Download Fonts window closed without a download.
    when_dialog_visible(QStringLiteral("openFontDownloadDialog"), [&](QDialog& offer) {
      ++offers;
      offer.reject();
    });
    create.click();
    CHECK(dialog.isVisible() && list.count() > 0 && !listed("Pobster") && unchanged());

    // A download that fails: the font file cannot be fetched.
    const auto served = setup.server.root.filePath(QStringLiteral("pobster-0.ttf"));
    CHECK(QFile::rename(served, served + QStringLiteral(".away")));
    when_dialog_visible(QStringLiteral("openFontDownloadDialog"), [&](QDialog& offer) {
      ++offers;
      auto& close = child<QPushButton>(offer, QStringLiteral("openFontCloseButton"));
      child<QPushButton>(offer, QStringLiteral("openFontDownloadButton")).click();
      CHECK(wait_until([&close] { return close.text() == QStringLiteral("Close"); }));
      close.click();
    });
    create.click();
    CHECK(dialog.isVisible() && list.count() > 0 && !listed("Pobster") && unchanged());
    CHECK(QFile::rename(served + QStringLiteral(".away"), served));

    // The download works: the layer is made, in that font.
    when_dialog_visible(QStringLiteral("openFontDownloadDialog"), [&](QDialog& offer) {
      ++offers;
      auto& close = child<QPushButton>(offer, QStringLiteral("openFontCloseButton"));
      child<QPushButton>(offer, QStringLiteral("openFontDownloadButton")).click();
      CHECK(wait_until([&close] { return close.text() == QStringLiteral("Close"); }));
      close.click();
    });
    create.click();
  });
  action->trigger();
  CHECK(seen == 1 && offers == 3);
  CHECK(listed("Pobster"));
  CHECK(document.layers().size() == layers_before + 1);
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == undo_before + 1);
  const auto& made = document.layers().back();
  CHECK(made.metadata().contains(patchy::kLayerMetadataText));
  CHECK(QString::fromStdString(made.metadata().at(patchy::kLayerMetadataText)) == QStringLiteral("Fresh Bakery"));
  CHECK(QString::fromStdString(made.metadata().at(patchy::kLayerMetadataTextFont)) == QStringLiteral("Pobster"));
  CHECK(made.opacity() == 1.0F && made.fill_opacity() == 1.0F);
  user_fonts::clear_user_font_store();
}

// Download Fonts in the question before an edit: the missing font itself arrives, and the edit goes
// on in it without another question.
void ui_missing_font_edit_prompt_downloads_the_font() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  FontServer server;
  const CatalogReset reset;
  open_fonts::set_catalog_for_testing({server.family("Jobster", "jobster", {lobster_as("Jobster")})});
  patchy::Document document(320, 240, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(320, 240, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  const auto id = document.add_layer(text_layer_in(document, "Text", "Jobster", 40)).id();
  MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Download"));
  QApplication::processEvents();
  int asked = 0;
  when_dialog_visible(QStringLiteral("missingTextFontDialog"), [&](QDialog& question) {
    ++asked;
    CHECK(child<QLabel>(question, QStringLiteral("missingTextFontDownloadLabel")).text().contains(QStringLiteral("Jobster")));
    // Download and Use: the window starts by itself and closes once the font arrived.
    child<QPushButton>(question, QStringLiteral("missingTextFontDownloadButton")).click();
  });
  MainWindowTestAccess::edit_text_layer(window, id);
  CHECK(wait_until([&window] {
    return MainWindowTestAccess::canvas(window)->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) != nullptr;
  }));
  CHECK(asked == 1 && listed("Jobster"));
  CHECK(find_top_level_dialog(QStringLiteral("missingTextFontDialog")) == nullptr);
  auto* editor = MainWindowTestAccess::canvas(window)->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr && editor->property("patchy.documentTextFamily").toString() == QStringLiteral("Jobster"));
  user_fonts::clear_user_font_store();
}

// Preferences > Tools offers the same list beside the other optional downloads.
void ui_preferences_downloads_and_deletes_the_google_fonts_list() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  (void)small_index();
  IndexSetup setup;
  MainWindow window;
  show_window(window);
  int seen = 0;
  when_dialog_visible(QStringLiteral("patchyPreferencesDialog"), [&](QDialog& dialog) {
    ++seen;
    auto& status = child<QLabel>(dialog, QStringLiteral("preferencesFontListStatus"));
    auto& download = child<QPushButton>(dialog, QStringLiteral("preferencesDownloadFontListButton"));
    auto& remove = child<QPushButton>(dialog, QStringLiteral("preferencesDeleteFontListButton"));
    CHECK(download.isEnabled() && !remove.isEnabled() && status.text().contains(QStringLiteral("not downloaded")));
    download.click();
    CHECK(patchy::ui::open_font_index_present() && !download.isEnabled() && remove.isEnabled());
    CHECK(!status.text().contains(QStringLiteral("not downloaded")));
    remove.click();
    CHECK(!patchy::ui::open_font_index_present() && download.isEnabled());
    dialog.reject();
  });
  MainWindowTestAccess::show_preferences(window);
  CHECK(seen == 1);
}

// Use Font sets the Type tool and nothing else: with a text layer selected whose font is missing,
// no edit starts and nothing asks about that font. The pick is the first recent font.
void ui_find_matching_font_never_edits_the_selected_layer() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  (void)small_index();  // registers Lobster
  const SettingsGroupRestorer match_settings{QStringLiteral("fontMatch")};
  const SettingsValueRestorer recent(QString::fromLatin1(patchy::ui::kFontPickerRecentFamiliesKey));
  MainWindow window;
  open_lobster_line(window);
  auto& document = MainWindowTestAccess::document(window);
  const auto id = document.add_layer(text_layer_in(document, "Text", "PatchyDefinitelyMissingFont844b", 10)).id();
  document.set_active_layer(id);
  bool asked = false;
  QString picked;
  when_dialog_visible(QStringLiteral("findMatchingFontDialog"), [&](QDialog& dialog) {
    child<QLineEdit>(dialog, QStringLiteral("findMatchingFontTextEdit")).setText(QStringLiteral("Fresh Bakery"));
    child<QPushButton>(dialog, QStringLiteral("findMatchingFontFindButton")).click();
    auto& list = child<QListWidget>(dialog, QStringLiteral("findMatchingFontResultList"));
    CHECK(list.count() > 0);
    picked = list.item(0)->text().section(QLatin1Char('\n'), 0, 0);
    picked.chop(QStringLiteral(" Regular").size());
    list.setCurrentRow(0);
    QTimer::singleShot(150, &window, [&asked] {
      if (auto* prompt = find_top_level_dialog(QStringLiteral("missingTextFontDialog")); prompt != nullptr) {
        asked = true;
        prompt->reject();
      }
    });
    child<QPushButton>(dialog, QStringLiteral("findMatchingFontUseButton")).click();
  });
  window.findChild<QAction*>(QStringLiteral("typeFindMatchingFontAction"))->trigger();
  process_events_for(300);
  CHECK(!asked && !picked.isEmpty());
  CHECK(MainWindowTestAccess::canvas(window)->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) == nullptr);
  const auto* layer = std::as_const(MainWindowTestAccess::document(window)).find_layer(id);
  CHECK(layer != nullptr && layer->metadata().at(patchy::kLayerMetadataTextFont) == "PatchyDefinitelyMissingFont844b");
  CHECK(patchy::ui::stored_recent_font_families().value(0) == picked);
}

void ui_script_find_matching_fonts_reads_the_google_fonts_list() {
  using patchy::test::ui::scripting_support::backlog_contains;
  using patchy::test::ui::scripting_support::run_script;
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  (void)small_index();
  IndexSetup setup;
  MainWindow window;
  open_lobster_line(window);
  // A script never downloads it.
  CHECK(run_script(window,
                   QStringLiteral("try { app.activeDocument.findMatchingFonts('Fresh Bakery', {openFonts: true}); } "
                                  "catch (e) { console.log('absent=' + e.message); }")));
  CHECK(backlog_contains(window, QStringLiteral("absent=")) && !patchy::ui::open_font_index_present());
  const auto& files = patchy::ui::open_font_index_files();
  for (const auto& file : files) {
    write_file(QDir(patchy::ui::open_font_index_folder()).filePath(file.name), read_file(file.url.toLocalFile()));
  }
  CHECK(run_script(window, QStringLiteral(R"JS(
    var rect = {x: 30, y: 25, width: 470, height: 110};
    var options = {rect: rect, openFonts: true, families: ['Kobster', 'Zono', 'Oswald']};
    var found = app.activeDocument.findMatchingFonts('Fresh Bakery', options).matches;
    console.log('first=' + found[0].family + '|' + found[0].installed);
    var plain = app.activeDocument.findMatchingFonts('Fresh Bakery', {rect: rect, families: ['Kobster', 'Oswald']}).matches;
    console.log('plain=' + (plain.length > 0 && plain.every(function (m) { return m.installed && m.family === 'Oswald'; })));
  )JS")));
  CHECK(backlog_contains(window, QStringLiteral("first=Kobster|false")));
  CHECK(backlog_contains(window, QStringLiteral("plain=true")));
}

// The published list and a real download: a line in a font this computer lacks is found, the font
// is fetched from Google Fonts and becomes the Type tool's font. PATCHY_FONT_INDEX_DIR names a local
// list instead, to check a new one before it is published.
void ui_find_matching_font_google_fonts_live() {
  if (qEnvironmentVariable("PATCHY_OPEN_FONT_LIVE") != QStringLiteral("1")) {
    patchy::test::skip("set PATCHY_OPEN_FONT_LIVE=1 to download from the real hosts");
  }
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  const SettingsGroupRestorer settings{QStringLiteral("fontMatch")};
  // The published list, through the window's own button, unless a local one is named.
  QTemporaryDir store;
  const bool download = qEnvironmentVariableIsEmpty("PATCHY_FONT_INDEX_DIR");
  if (download) {
    set_index_folder(store.filePath(QStringLiteral("font-index")));
  }
  const auto reset = qScopeGuard([download] {
    if (download) {
      (void)patchy::ui::delete_open_font_index(nullptr);
      set_index_folder(QString());
    }
  });
  if (download) {
    MainWindow first;
    open_lobster_line(first);
    when_dialog_visible(QStringLiteral("findMatchingFontDialog"), [&](QDialog& dialog) {
      child<QPushButton>(dialog, QStringLiteral("findMatchingFontGoogleFontsButton")).click();
      CHECK(child<QCheckBox>(dialog, QStringLiteral("findMatchingFontGoogleFontsCheck")).isChecked());
      std::printf("list: %s\n",
                  child<QLabel>(dialog, QStringLiteral("findMatchingFontStatusLabel")).text().toUtf8().constData());
      dialog.reject();
    });
    first.findChild<QAction*>(QStringLiteral("typeFindMatchingFontAction"))->trigger();
  }
  CHECK(patchy::ui::open_font_index_present());
  const auto index = patchy::ui::OpenFontIndex::load();
  CHECK(index != nullptr);
  const auto family = QStringLiteral("Fjord One");  // its font calls itself Fjord
  patchy::ui::FontMatchRequest request;
  request.text = QStringLiteral("Harbour Lights");
  request.selection = lobster_line(request.text, 60);
  request.open_families = QStringList{family};
  const std::atomic<bool> cancel{false};
  const auto one = index->match(request, cancel);
  CHECK(one.candidates.size() == 1U);
  const auto ink = index->draw(one.candidates, request.text, 60).front();
  CHECK(ink.has_value());
  QImage picture(ink->width + 60, ink->height + 60, QImage::Format_RGBA8888);
  picture.fill(Qt::white);
  for (int y = 0; y < ink->height; ++y) {
    for (int x = 0; x < ink->width; ++x) {
      const int value = 255 - static_cast<int>(std::lround(ink->at(x, y) * 255.0));
      picture.setPixelColor(x + 30, y + 30, QColor(value, value, value));
    }
  }
  MainWindow window;
  open_line(window, picture, QRect(30, 30, ink->width, ink->height));
  when_dialog_visible(QStringLiteral("findMatchingFontDialog"), [&](QDialog& dialog) {
    child<QLineEdit>(dialog, QStringLiteral("findMatchingFontTextEdit")).setText(request.text);
    QElapsedTimer clock;
    clock.start();
    child<QPushButton>(dialog, QStringLiteral("findMatchingFontFindButton")).click();
    std::printf("searched in %lld ms: %s\n", static_cast<long long>(clock.elapsed()),
                child<QLabel>(dialog, QStringLiteral("findMatchingFontStatusLabel")).text().toUtf8().constData());
    auto& list = child<QListWidget>(dialog, QStringLiteral("findMatchingFontResultList"));
    process_events_for(30);
    save_widget_artifact("ui_find_matching_font_google_fonts_live", dialog);
    CHECK(list.count() > 0 && list.item(0)->text().startsWith(family));
    when_dialog_visible(QStringLiteral("openFontDownloadDialog"), [&](QDialog& offer) {
      auto& close = child<QPushButton>(offer, QStringLiteral("openFontCloseButton"));
      child<QPushButton>(offer, QStringLiteral("openFontDownloadButton")).click();
      CHECK(wait_until([&close] { return close.text() == QStringLiteral("Close"); }, 60000));
      close.click();
    });
    list.setCurrentRow(0);
    child<QPushButton>(dialog, QStringLiteral("findMatchingFontUseButton")).click();
    if (dialog.isVisible()) {
      dialog.reject();
    }
  });
  window.findChild<QAction*>(QStringLiteral("typeFindMatchingFontAction"))->trigger();
  CHECK(listed("Fjord"));
  CHECK(child<QFontComboBox>(window, QStringLiteral("textFontCombo")).currentFont().family() == QStringLiteral("Fjord"));
  user_fonts::clear_user_font_store();
}

}  // namespace

std::vector<patchy::test::TestCase> open_font_tests() {
  return {
      {"ui_open_font_catalog_finds_families_by_name", ui_open_font_catalog_finds_families_by_name},
      {"ui_open_font_catalog_skips_unusable_entries", ui_open_font_catalog_skips_unusable_entries},
      {"ui_open_font_stand_ins_are_in_the_catalog", ui_open_font_stand_ins_are_in_the_catalog},
      {"ui_open_font_stand_ins_skip_unusable_lines", ui_open_font_stand_ins_skip_unusable_lines},
      {"ui_missing_fonts_dialog_uses_a_measured_stand_in", ui_missing_fonts_dialog_uses_a_measured_stand_in},
      {"ui_open_font_download_reports_each_failure_and_goes_on",
       ui_open_font_download_reports_each_failure_and_goes_on},
      {"ui_open_font_download_without_a_connection_fails_once",
       ui_open_font_download_without_a_connection_fails_once},
      {"ui_open_font_download_cancel_keeps_finished_families", ui_open_font_download_cancel_keeps_finished_families},
      {"ui_open_font_store_removes_and_restores_whole_families",
       ui_open_font_store_removes_and_restores_whole_families},
      {"ui_open_font_dialog_downloads_and_sums_up", ui_open_font_dialog_downloads_and_sums_up},
      {"ui_open_font_install_copies_a_family_for_other_programs",
       ui_open_font_install_copies_a_family_for_other_programs},
      {"ui_open_font_dialog_installs_for_all_apps_when_ticked",
       ui_open_font_dialog_installs_for_all_apps_when_ticked},
      {"ui_missing_fonts_dialog_offers_open_fonts", ui_missing_fonts_dialog_offers_open_fonts},
      {"ui_open_font_download_live", ui_open_font_download_live},
      {"ui_find_matching_font_google_fonts_live", ui_find_matching_font_google_fonts_live},
      {"ui_open_font_index_ranks_fonts_that_are_not_installed", ui_open_font_index_ranks_fonts_that_are_not_installed},
      {"ui_script_find_matching_fonts_reads_the_google_fonts_list",
       ui_script_find_matching_fonts_reads_the_google_fonts_list},
      {"ui_find_matching_font_searches_google_fonts", ui_find_matching_font_searches_google_fonts},
      {"ui_find_matching_font_never_edits_the_selected_layer", ui_find_matching_font_never_edits_the_selected_layer},
      {"ui_find_matching_font_create_text_layer_waits_for_the_download",
       ui_find_matching_font_create_text_layer_waits_for_the_download},
      {"ui_missing_font_edit_prompt_downloads_the_font", ui_missing_font_edit_prompt_downloads_the_font},
      {"ui_missing_fonts_dialog_says_what_font_match_knows", ui_missing_fonts_dialog_says_what_font_match_knows},
      {"ui_missing_font_edit_prompt_downloads_and_uses_a_stand_in",
       ui_missing_font_edit_prompt_downloads_and_uses_a_stand_in},
      {"ui_preferences_downloads_and_deletes_the_google_fonts_list",
       ui_preferences_downloads_and_deletes_the_google_fonts_list},
      {"ui_adding_a_font_never_edits_the_selected_layer", ui_adding_a_font_never_edits_the_selected_layer},
      {"ui_font_picker_marks_fonts_only_patchy_has", ui_font_picker_marks_fonts_only_patchy_has},
  };
}
