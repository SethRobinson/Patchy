// Install Script from URL / from File (docs/scripting-packages.md): the https rule and
// the GitHub rewrites, content detection, the zip entry checks, the package layouts,
// version comparison, the risk box that is asked every time, cancel writing nothing,
// the menu refresh, the author link, the .patchyscript drop and double-click and the download path
// through a loopback test server (no network).

#include "core/document.hpp"
#include "formats/ora_document_io.hpp"
#include "psd/psd_document_io.hpp"
#include "test_harness.hpp"
#include "ui/main_window.hpp"
#include "ui/package_info.hpp"
#include "ui/qt_paths.hpp"
#include "ui/script_editor_dialog.hpp"
#include "ui/script_engine.hpp"
#include "ui/script_folders.hpp"
#include "ui/script_install.hpp"
#include "ui/script_install_dialog.hpp"
#include "ui/script_install_download.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"
#include "unicode_path_names.hpp"
#include "scripting_test_support.hpp"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QDialog>
#include <QDir>
#include <QDirIterator>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMimeData>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QStatusBar>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QUrl>

#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace patchy::test::ui;
namespace scripting_support = patchy::test::ui::scripting_support;
using patchy::ui::PackageVersionOrder;
using patchy::ui::ScriptInstallKind;
using patchy::ui::MainWindowTestAccess;

std::vector<std::uint8_t> to_vector(const QByteArray& bytes) {
  const auto* data = reinterpret_cast<const std::uint8_t*>(bytes.constData());
  return {data, data + bytes.size()};
}

QByteArray zip_of(const std::vector<std::pair<std::string, QByteArray>>& files) {
  std::vector<patchy::ora::detail::ZipEntry> entries;
  for (const auto& [name, bytes] : files) {
    entries.push_back({name, to_vector(bytes), true});
  }
  const auto zip = patchy::ora::detail::zip_archive(entries);
  return QByteArray(reinterpret_cast<const char*>(zip.data()), static_cast<qsizetype>(zip.size()));
}

QByteArray script_source(const char* name, const char* version = nullptr, const char* extra = nullptr) {
  QByteArray source = "// @name " + QByteArray(name) + "\n// @author Test <b>Author</b>\n";
  if (version != nullptr) {
    source += "// @version " + QByteArray(version) + "\n";
  }
  if (extra != nullptr) {
    source += QByteArray(extra) + "\n";
  }
  source += "// @description A test script.\nconsole.log('hi');\n";
  return source;
}

QByteArray manifest(const char* name, const char* version, const char* extra = "") {
  return QByteArray("{\"name\": \"") + name + "\", \"version\": \"" + version + "\", \"author\": \"Pack Author\"" +
         extra + "}";
}

void write_file(const QString& path, const QByteArray& bytes) {
  QDir().mkpath(QFileInfo(path).absolutePath());
  QFile file(path);
  CHECK(file.open(QIODevice::WriteOnly));
  file.write(bytes);
}

QByteArray read_file(const QString& path) {
  QFile file(path);
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

// Every file and folder below `root`, relative, sorted: the "nothing was written" check.
QStringList listing(const QString& root) {
  QStringList entries;
  QDirIterator it(root, QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System,
                  QDirIterator::Subdirectories);
  while (it.hasNext()) {
    entries << QDir(root).relativeFilePath(it.next()) + QLatin1Char('|') + QString::number(it.fileInfo().size());
  }
  entries.sort();
  return entries;
}

// Points the user scripts folder at a test-owned folder for one test and puts the
// suite's folder back afterwards.
struct ScriptsFolderScope {
  QString previous = qEnvironmentVariable("PATCHY_USER_SCRIPTS_DIR");
  QString root;

  explicit ScriptsFolderScope(const QString& name) {
    ensure_artifact_dir();
    root = QDir::current().absoluteFilePath(QStringLiteral("test-artifacts/script-install/") + name);
    if (QFileInfo::exists(root)) {
      CHECK(remove_test_scratch_dir(root));
    }
    CHECK(QDir().mkpath(root));
    qputenv("PATCHY_USER_SCRIPTS_DIR", root.toUtf8());
  }
  ~ScriptsFolderScope() {
    qputenv("PATCHY_USER_SCRIPTS_DIR", previous.toUtf8());
    (void)remove_test_scratch_dir(root);
  }
  ScriptsFolderScope(const ScriptsFolderScope&) = delete;
  ScriptsFolderScope& operator=(const ScriptsFolderScope&) = delete;
};

patchy::ui::ScriptInstallPlan plan_of(const QByteArray& bytes, const QString& hint) {
  const auto inspection = patchy::ui::inspect_script_install(bytes, hint, QStringLiteral("test"));
  CHECK(inspection.plan.has_value());
  if (!inspection.plan) {
    std::printf("unexpected inspection error: %s\n", inspection.error.toUtf8().constData());
    return {};
  }
  return *inspection.plan;
}

QString inspection_error(const QByteArray& bytes, const QString& hint,
                         const patchy::ui::PackageArchiveLimits& limits = {}) {
  const auto inspection = patchy::ui::inspect_script_install(bytes, hint, QStringLiteral("test"), limits);
  CHECK(!inspection.plan.has_value());
  return inspection.error;
}

// Answers the confirmation once it shows: ticks the risk box when `tick`, then presses
// Install (accept) or Cancel. `look` sees the dialog first.
void answer_confirmation(bool tick, bool accept, std::function<void(QDialog&)> look = {}) {
  when_dialog_visible(QStringLiteral("installScriptDialog"), [tick, accept, look](QDialog& dialog) {
    if (look) {
      look(dialog);
    }
    auto* trust = dialog.findChild<QCheckBox*>(QStringLiteral("installScriptTrustCheckBox"));
    auto* install = dialog.findChild<QPushButton*>(QStringLiteral("installScriptInstallButton"));
    CHECK(trust != nullptr && install != nullptr);
    if (trust == nullptr || install == nullptr) {
      dialog.reject();
      return;
    }
    if (tick) {
      trust->setChecked(true);
    }
    if (accept) {
      install->click();
    }
    if (dialog.isVisible()) {
      dialog.reject();
    }
  });
}

// A one-shot HTTP/1.1 server on 127.0.0.1: answers each request from `respond` (path ->
// raw response bytes), then closes the connection.
struct LoopbackServer {
  QTcpServer server;
  std::function<QByteArray(const QByteArray& path)> respond;
  int requests = 0;

  LoopbackServer() {
    QObject::connect(&server, &QTcpServer::newConnection, &server, [this] {
      while (auto* socket = server.nextPendingConnection()) {
        QObject::connect(socket, &QTcpSocket::readyRead, socket, [this, socket] {
          const auto request = socket->readAll();
          if (!request.contains("\r\n\r\n")) {
            return;
          }
          ++requests;
          const auto path = request.split(' ').value(1);
          socket->write(respond ? respond(path) : QByteArray("HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n\r\n"));
          socket->flush();
          socket->disconnectFromHost();
        });
        QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
      }
    });
    CHECK(server.listen(QHostAddress::LocalHost));
  }
  [[nodiscard]] QString base() const { return QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort()); }
  static QByteArray ok(const QByteArray& body) {
    return "HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\nContent-Length: " +
           QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
  }
  static QByteArray redirect(const QString& to) {
    return "HTTP/1.1 302 Found\r\nLocation: " + to.toUtf8() + "\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
  }
};

// Sends every https address the installer fetches to the loopback server instead (the
// path kept), and clears that again at the end of the test.
struct RewriteScope {
  explicit RewriteScope(const QString& base) {
    patchy::ui::set_script_install_url_rewrite_for_testing([base](const QUrl& url) {
      return QUrl(base + url.path(QUrl::FullyEncoded));
    });
  }
  ~RewriteScope() { patchy::ui::set_script_install_url_rewrite_for_testing({}); }
  RewriteScope(const RewriteScope&) = delete;
  RewriteScope& operator=(const RewriteScope&) = delete;
};

bool wait_for(patchy::ui::ScriptInstallDownload& download) {
  if (!download.running()) {
    return true;
  }
  QEventLoop loop;
  QObject::connect(&download, &patchy::ui::ScriptInstallDownload::finished, &loop, &QEventLoop::quit);
  QTimer::singleShot(20000, &loop, &QEventLoop::quit);
  loop.exec();
  return !download.running();
}

QAction* script_action(patchy::ui::MainWindow& window, const QString& relative_path) {
  return window.findChild<QAction*>(QStringLiteral("scriptAction.") +
                                    patchy::ui::script_hotkey_command_id(relative_path));
}

// --------------------------------------------------------------------------------------

void ui_script_install_url_is_https_only_and_rewrites_github_links() {
  using patchy::ui::script_install_url;
  for (const auto* refused : {"", "   ", "http://example.com/a.js", "ftp://example.com/a.js", "file:///C:/a.js",
                              "javascript:alert(1)", "example.com/a.js", "C:\\scripts\\a.js", "https://"}) {
    const auto check = script_install_url(QString::fromUtf8(refused));
    CHECK(!check.error.isEmpty());
    CHECK(!check.url.isValid() || check.url.isEmpty());
  }
  CHECK(script_install_url(QStringLiteral("http://example.com/a.js")).error.contains(QStringLiteral("https://")));
  const auto plain = script_install_url(QStringLiteral(" https://example.com/scripts/suite.js?x=1 "));
  CHECK(plain.error.isEmpty() && plain.url == QUrl(QStringLiteral("https://example.com/scripts/suite.js?x=1")));
  const auto blob = script_install_url(
      QStringLiteral("https://github.com/someone/patchy-suite/blob/main/dist/patchy-suite.js#L10"));
  CHECK(blob.error.isEmpty());
  CHECK(blob.url == QUrl(QStringLiteral("https://raw.githubusercontent.com/someone/patchy-suite/main/dist/patchy-suite.js")));
  const auto raw_page = script_install_url(QStringLiteral("https://github.com/a/b/raw/v1.2/x.patchyscript"));
  CHECK(raw_page.url == QUrl(QStringLiteral("https://raw.githubusercontent.com/a/b/v1.2/x.patchyscript")));
  const auto repo = script_install_url(QStringLiteral("https://github.com/a/b"));
  CHECK(repo.url == QUrl(QStringLiteral("https://github.com/a/b")));  // not a file page: as typed
  const auto gist = script_install_url(QStringLiteral("https://gist.github.com/someone/0123abcd#file-tool-js"));
  CHECK(gist.url == QUrl(QStringLiteral("https://gist.github.com/someone/0123abcd/raw")));
  const auto gist_raw = script_install_url(
      QStringLiteral("https://gist.githubusercontent.com/someone/0123abcd/raw/f00/tool.js"));
  CHECK(gist_raw.url == QUrl(QStringLiteral("https://gist.githubusercontent.com/someone/0123abcd/raw/f00/tool.js")));
}

void ui_script_install_detects_scripts_and_packages_by_content() {
  // A raw script named like a zip is still a script, and a zip named like a script a package.
  const auto script = plan_of(script_source("Hello", "1.0"), QStringLiteral("download.zip"));
  CHECK(script.kind == ScriptInstallKind::Script);
  CHECK(script.install_name == QStringLiteral("Hello.js"));  // the name hint is no .js: @name
  CHECK(script.display_name == QStringLiteral("Hello") && script.info.version == QStringLiteral("1.0"));
  const auto named = plan_of(script_source("Hello"), QStringLiteral("my tool!.js"));
  CHECK(named.install_name == QStringLiteral("my tool.js"));
  const auto package = plan_of(zip_of({{"tool.js", script_source("Tool")}}), QStringLiteral("tool.js"));
  CHECK(package.kind == ScriptInstallKind::Package);
  CHECK(inspection_error(QByteArrayLiteral("<!DOCTYPE html><html><body>GitHub</body></html>"),
                         QStringLiteral("suite.js"))
            .contains(QStringLiteral("raw")));
  CHECK(!inspection_error(QByteArray("\x89PNG\r\n\x1a\n\0\0\0", 11), QStringLiteral("x.js")).isEmpty());
  CHECK(!inspection_error(QByteArray("\xff\xfe\xfd not utf-8", 14), QStringLiteral("x.js")).isEmpty());
  CHECK(!inspection_error(QByteArray(), QStringLiteral("x.js")).isEmpty());
  CHECK(patchy::ui::is_script_package_file_name(QStringLiteral("C:/x/Suite-1.3.PatchyScript")));
  CHECK(!patchy::ui::is_script_package_file_name(QStringLiteral("suite.zip")));
}

void ui_script_install_refuses_unsafe_zip_entries_and_limits() {
  for (const auto* bad : {"../escape.js", "folder/../../escape.js", "C:/drive.js", "folder\\back.js", "/absolute.js"}) {
    const auto error = inspection_error(zip_of({{"ok.js", script_source("Ok")}, {bad, QByteArrayLiteral("x")}}),
                                        QStringLiteral("p.zip"));
    CHECK(error.contains(QStringLiteral("outside the package")));
  }
  patchy::ui::PackageArchiveLimits tight;
  tight.max_entries = 3;
  CHECK(!inspection_error(zip_of({{"a.js", script_source("A")},
                                  {"b.js", script_source("B")},
                                  {"c.js", script_source("C")},
                                  {"d.js", script_source("D")}}),
                          QStringLiteral("p.zip"), tight)
             .isEmpty());
  patchy::ui::PackageArchiveLimits small_entries;
  small_entries.max_entry_bytes = 64;
  CHECK(!inspection_error(zip_of({{"big.js", script_source("Big") + QByteArray(4096, 'x')}}), QStringLiteral("p.zip"),
                          small_entries)
             .isEmpty());
  patchy::ui::PackageArchiveLimits small_package;
  small_package.max_package_bytes = 32;
  CHECK(inspection_error(zip_of({{"a.js", script_source("A")}}), QStringLiteral("p.zip"), small_package)
            .contains(QStringLiteral("64 MB")));
  CHECK(!inspection_error(script_source("A") + QByteArray(128, 'x'), QStringLiteral("a.js"), small_entries).isEmpty());
  // Not scripts: a theme package, a zip of pictures, a damaged zip.
  CHECK(inspection_error(zip_of({{"theme.json", QByteArrayLiteral("{}")}, {"scripts/main.js", script_source("T")}}),
                         QStringLiteral("t.zip"))
            .contains(QStringLiteral("theme")));
  CHECK(inspection_error(zip_of({{"a.png", QByteArrayLiteral("png")}}), QStringLiteral("p.zip"))
            .contains(QStringLiteral("script.json")));
  CHECK(!inspection_error(QByteArrayLiteral("PK\x03\x04 broken"), QStringLiteral("p.zip")).isEmpty());
  CHECK(!inspection_error(zip_of({{"script.json", QByteArrayLiteral("not json")}, {"a.js", script_source("A")}}),
                          QStringLiteral("p.zip"))
             .isEmpty());
}

void ui_script_install_package_layouts_and_names() {
  // Files at the root: the folder is the file's own name.
  const auto root = plan_of(zip_of({{"suite.js", script_source("Suite")}, {"luts/warm.cube", QByteArrayLiteral("L")}}),
                            QStringLiteral("Patchy Suite.patchyscript"));
  CHECK(root.install_name == QStringLiteral("Patchy Suite"));
  CHECK(root.files.size() == 2 && root.files[0].path == QStringLiteral("luts/warm.cube") &&
        root.files[1].path == QStringLiteral("suite.js"));
  // One top folder (what zipping a folder gives): that folder is the package, and
  // macOS's __MACOSX clutter does not count as a second one.
  const auto nested = plan_of(zip_of({{"suite-folder/suite.js", script_source("Suite")},
                                      {"suite-folder/luts/warm.cube", QByteArrayLiteral("L")},
                                      {"__MACOSX/suite-folder/._suite.js", QByteArrayLiteral("junk")}}),
                              QStringLiteral("download.zip"));
  CHECK(nested.install_name == QStringLiteral("suite-folder"));
  CHECK(nested.files.size() == 2 && nested.files[1].path == QStringLiteral("suite.js"));
  // Two top folders: the root is the package and both folders install inside it.
  const auto two = plan_of(zip_of({{"a/one.js", script_source("One")}, {"b/two.js", script_source("Two")}}),
                           QStringLiteral("pair.zip"));
  CHECK(two.install_name == QStringLiteral("pair") && two.scripts.size() == 2 &&
        two.files[0].path == QStringLiteral("a/one.js"));
  // script.json's name wins over the folder and the file name, so a versioned file name
  // still updates the installed package.
  const auto named = plan_of(zip_of({{"x/script.json", manifest("Fancy Tools", "1.3",
                                                                 ", \"homepage\": \"https://example.com/fancy\"")},
                                     {"x/tool.js", script_source("Tool")}}),
                             QStringLiteral("fancy-1.3.patchyscript"));
  CHECK(named.install_name == QStringLiteral("Fancy Tools") && named.display_name == QStringLiteral("Fancy Tools"));
  CHECK(named.info.version == QStringLiteral("1.3") && named.info.author == QStringLiteral("Pack Author"));
  CHECK(named.info.homepage == QStringLiteral("https://example.com/fancy"));
  // A bad homepage in script.json is ignored with a warning.
  const auto bad_home = plan_of(zip_of({{"script.json", manifest("P", "1", ", \"homepage\": \"javascript:alert(1)\"")},
                                        {"t.js", script_source("T")}}),
                                QStringLiteral("p.zip"));
  CHECK(bad_home.info.homepage.isEmpty() && !bad_home.warnings.isEmpty());
  CHECK(inspection_error(zip_of({{"script.json", manifest("Empty", "1")}}), QStringLiteral("p.zip"))
            .contains(QStringLiteral(".js")));
  // Names never reach outside the folder, and a bundled folder's name is refused.
  CHECK(patchy::ui::sanitize_script_install_name(QStringLiteral("..\\..\\evil:name/x")) == QStringLiteral("evilnamex"));
  CHECK(patchy::ui::sanitize_script_install_name(QStringLiteral("CON")) == QStringLiteral("_CON"));
  CHECK(patchy::ui::sanitize_script_install_name(QStringLiteral(".patchy-install-x")) == QStringLiteral("patchy-install-x"));
  const auto games = plan_of(zip_of({{"Games/snake.js", script_source("Snake")}}), QStringLiteral("g.zip"));
  CHECK(!patchy::ui::script_install_name_conflict(games, patchy::ui::MainWindow::bundled_scripts_directory()).isEmpty());
  CHECK(patchy::ui::script_install_name_conflict(root, patchy::ui::MainWindow::bundled_scripts_directory()).isEmpty());
}

void ui_script_install_compares_versions_with_what_is_installed() {
  using patchy::ui::compare_package_versions;
  CHECK(compare_package_versions(QStringLiteral("1.2"), QStringLiteral("1.3")) == PackageVersionOrder::Newer);
  CHECK(compare_package_versions(QStringLiteral("1.10"), QStringLiteral("1.9")) == PackageVersionOrder::Older);
  CHECK(compare_package_versions(QStringLiteral("1.2"), QStringLiteral("1.2.0")) == PackageVersionOrder::Same);
  CHECK(compare_package_versions(QString(), QStringLiteral("1.2")) == PackageVersionOrder::Unknown);
  CHECK(compare_package_versions(QStringLiteral("1.2"), QString()) == PackageVersionOrder::Unknown);
  CHECK(compare_package_versions(QStringLiteral("beta"), QStringLiteral("1.2")) == PackageVersionOrder::Unknown);
  CHECK(compare_package_versions(QStringLiteral("1.2"), QStringLiteral("1.3-rc1")) == PackageVersionOrder::Unknown);

  ScriptsFolderScope scope(QStringLiteral("versions"));
  write_file(scope.root + QStringLiteral("/Hello.js"), script_source("Hello", "1.3"));
  write_file(scope.root + QStringLiteral("/Fancy Tools/script.json"), manifest("Fancy Tools", "1.3"));
  write_file(scope.root + QStringLiteral("/Fancy Tools/tool.js"), script_source("Tool"));
  const auto target_for = [&scope](const QByteArray& bytes, const QString& hint) {
    return patchy::ui::script_install_target(plan_of(bytes, hint), scope.root);
  };
  auto target = target_for(script_source("Hello", "1.4"), QStringLiteral("Hello.js"));
  CHECK(target.exists && target.installed_version == QStringLiteral("1.3") && target.order == PackageVersionOrder::Newer);
  target = target_for(script_source("Hello", "1.3"), QStringLiteral("Hello.js"));
  CHECK(target.order == PackageVersionOrder::Same);
  target = target_for(script_source("Hello", "1.2"), QStringLiteral("Hello.js"));
  CHECK(target.order == PackageVersionOrder::Older);
  target = target_for(script_source("Hello"), QStringLiteral("Hello.js"));
  CHECK(target.exists && target.order == PackageVersionOrder::Unknown);
  target = target_for(script_source("New"), QStringLiteral("New.js"));
  CHECK(!target.exists);
  target = target_for(zip_of({{"script.json", manifest("Fancy Tools", "1.2")}, {"tool.js", script_source("Tool")}}),
                      QStringLiteral("f.zip"));
  CHECK(target.exists && !target.wrong_kind && target.order == PackageVersionOrder::Older);
  // A header with a version that is not dotted numbers.
  target = target_for(script_source("Hello", "two"), QStringLiteral("Hello.js"));
  CHECK(target.order == PackageVersionOrder::Unknown);
}

// The dialog's question per comparison, the button that answers it, and Cancel as the
// default for an older version.
void ui_script_install_dialog_states_each_version_case() {
  ScriptsFolderScope scope(QStringLiteral("dialog-cases"));
  write_file(scope.root + QStringLiteral("/Hello.js"), script_source("Hello", "1.3"));
  struct Case {
    QByteArray source;
    QString heading;
    QString button;
    bool cancel_default;
  };
  const std::vector<Case> cases{
      {script_source("Hello", "1.4"), QStringLiteral("Update Hello from 1.3 to 1.4?"), QStringLiteral("Update"), false},
      {script_source("Hello", "1.3"), QStringLiteral("Hello 1.3 is already installed. Install it again?"),
       QStringLiteral("Reinstall"), false},
      {script_source("Hello", "1.2"),
       QStringLiteral("You have 1.3 installed. This is 1.2, an older version. Replace it anyway?"),
       QStringLiteral("Replace"), true},
      {script_source("Hello"),
       QStringLiteral("Hello is already installed (installed version: 1.3, this version: (none)). Replace it?"),
       QStringLiteral("Replace"), false},
      {script_source("Hello", "nightly"),
       QStringLiteral("Hello is already installed (installed version: 1.3, this version: nightly). Replace it?"),
       QStringLiteral("Replace"), false},
  };
  for (const auto& item : cases) {
    const auto plan = plan_of(item.source, QStringLiteral("Hello.js"));
    bool seen = false;
    answer_confirmation(false, false, [&](QDialog& dialog) {
      seen = true;
      auto* heading = dialog.findChild<QLabel*>(QStringLiteral("installScriptHeading"));
      auto* install = dialog.findChild<QPushButton*>(QStringLiteral("installScriptInstallButton"));
      auto* cancel = dialog.findChild<QPushButton*>(QStringLiteral("installScriptCancelButton"));
      CHECK(heading != nullptr && heading->text() == item.heading);
      if (heading != nullptr && heading->text() != item.heading) {
        std::printf("heading: %s\n", heading->text().toUtf8().constData());
      }
      CHECK(install != nullptr && install->text() == item.button && !install->isEnabled());
      CHECK(cancel != nullptr && cancel->isDefault() == item.cancel_default);
      CHECK(install != nullptr && install->isDefault() == !item.cancel_default);
      // Ticking enables the button; an older version still keeps Cancel the default.
      dialog.findChild<QCheckBox*>(QStringLiteral("installScriptTrustCheckBox"))->setChecked(true);
      CHECK(install != nullptr && install->isEnabled());
      CHECK(cancel != nullptr && cancel->isDefault() == item.cancel_default);
    });
    CHECK(!patchy::ui::request_script_install_confirmation(
        nullptr, plan, patchy::ui::script_install_target(plan, scope.root)));
    CHECK(seen);
  }
  // A package made for a newer Patchy says so, and can still be installed.
  const auto future = plan_of(zip_of({{"script.json", manifest("Future", "1", ", \"minPatchyVersion\": \"999.0\"")},
                                      {"f.js", script_source("F")}}),
                              QStringLiteral("f.zip"));
  bool warned = false;
  answer_confirmation(true, true, [&](QDialog& dialog) {
    auto* note = dialog.findChild<QLabel*>(QStringLiteral("installScriptNeedsNewerPatchy"));
    warned = note != nullptr && note->text().contains(QStringLiteral("999.0")) &&
             note->text().contains(patchy::ui::running_patchy_version());
  });
  CHECK(patchy::ui::request_script_install_confirmation(nullptr, future,
                                                        patchy::ui::script_install_target(future, scope.root)));
  CHECK(warned);
}

// Install is disabled until the box is ticked, a click while unticked does nothing, and
// every dialog starts unticked again, a reinstall of the same file included. The risk
// text names what the API allows.
void ui_script_install_dialog_asks_for_the_risks_every_time() {
  ScriptsFolderScope scope(QStringLiteral("risks"));
  const auto plan = plan_of(script_source("Hello", "1.0"), QStringLiteral("Hello.js"));
  const auto target = patchy::ui::script_install_target(plan, scope.root);
  for (int round = 0; round < 2; ++round) {
    bool looked = false;
    when_dialog_visible(QStringLiteral("installScriptDialog"), [&](QDialog& dialog) {
      looked = true;
      auto* trust = dialog.findChild<QCheckBox*>(QStringLiteral("installScriptTrustCheckBox"));
      auto* install = dialog.findChild<QPushButton*>(QStringLiteral("installScriptInstallButton"));
      auto* risks = dialog.findChild<QLabel*>(QStringLiteral("installScriptRisks"));
      CHECK(trust != nullptr && !trust->isChecked());
      CHECK(trust != nullptr &&
            trust->text() == QStringLiteral("I understand the risks and trust where this script came from"));
      CHECK(install != nullptr && !install->isEnabled());
      CHECK(risks != nullptr && risks->textFormat() == Qt::PlainText);
      CHECK(risks != nullptr && risks->text().contains(QStringLiteral("open documents")) &&
            risks->text().contains(QStringLiteral("any file your user account can")) &&
            risks->text().contains(QStringLiteral("Patchy has not reviewed this script")));
      if (install != nullptr) {
        install->click();  // disabled: nothing happens
      }
      CHECK(dialog.isVisible());
      trust->setChecked(true);
      CHECK(install != nullptr && install->isEnabled());
      trust->setChecked(false);
      CHECK(install != nullptr && !install->isEnabled());
      dialog.reject();
    });
    CHECK(!patchy::ui::request_script_install_confirmation(nullptr, plan, target));
    CHECK(looked);
  }
}

// Cancel at every step writes nothing: the address dialog, a running download, the
// confirmation, and the replace question of an installed script.
void ui_script_install_cancel_at_any_step_writes_nothing() {
  ScriptsFolderScope scope(QStringLiteral("cancel"));
  write_file(scope.root + QStringLiteral("/Hello.js"), script_source("Hello", "1.0"));
  write_file(scope.root + QStringLiteral("/Pack/script.json"), manifest("Pack", "1.0"));
  write_file(scope.root + QStringLiteral("/Pack/tool.js"), script_source("Tool"));
  const auto before = listing(scope.root);
  patchy::ui::MainWindow window;
  show_window_empty(window);

  // The address dialog, cancelled before any download.
  when_dialog_visible(QStringLiteral("installScriptUrlDialog"), [](QDialog& dialog) { dialog.reject(); });
  CHECK(window.install_script_from_url().isEmpty());
  // A download that never answers, cancelled while it runs.
  QTcpServer silent;
  CHECK(silent.listen(QHostAddress::LocalHost));
  {
    RewriteScope rewrite(QStringLiteral("http://127.0.0.1:%1").arg(silent.serverPort()));
    when_dialog_visible(QStringLiteral("installScriptUrlDialog"), [](QDialog& dialog) {
      dialog.findChild<QLineEdit*>(QStringLiteral("installScriptUrlEdit"))->setText(QStringLiteral("https://example.com/x.js"));
      dialog.findChild<QPushButton*>(QStringLiteral("installScriptUrlDownloadButton"))->click();
      process_events_for(100);
      CHECK(dialog.findChild<QWidget*>(QStringLiteral("installScriptUrlProgress"))->isVisible());
      dialog.findChild<QPushButton*>(QStringLiteral("installScriptUrlCancelButton"))->click();
    });
    CHECK(window.install_script_from_url().isEmpty());
  }
  // The confirmation, cancelled; then the box ticked but Cancel pressed.
  const auto new_file = QDir(scope.root).filePath(QStringLiteral("../cancel-new.js"));
  write_file(new_file, script_source("Brand New", "1.0"));
  answer_confirmation(false, false);
  CHECK(window.install_script_from_file(new_file).isEmpty());
  answer_confirmation(true, false);
  CHECK(window.install_script_from_file(new_file).isEmpty());
  // The replace question of an installed script and of an installed package.
  const auto update_file = QDir(scope.root).filePath(QStringLiteral("../Hello.js"));
  write_file(update_file, script_source("Hello", "2.0"));
  answer_confirmation(true, false);
  CHECK(window.install_script_from_file(update_file).isEmpty());
  const auto update_package = QDir(scope.root).filePath(QStringLiteral("../pack.patchyscript"));
  write_file(update_package, zip_of({{"script.json", manifest("Pack", "2.0")}, {"tool.js", script_source("Tool 2")}}));
  answer_confirmation(true, false);
  CHECK(window.install_script_from_file(update_package).isEmpty());
  CHECK(listing(scope.root) == before);
  QFile::remove(new_file);
  QFile::remove(update_file);
  QFile::remove(update_package);
}

// The installs themselves: a raw script, a package with a luts/ folder, an update that
// replaces the old folder whole, and the menu listing the new scripts right away.
void ui_script_install_from_file_installs_and_refreshes_the_menu() {
  ScriptsFolderScope scope(QStringLiteral("install"));
  patchy::ui::MainWindow window;
  show_window_empty(window);
  const auto outside = QDir(scope.root).absoluteFilePath(QStringLiteral("../install-sources"));
  CHECK(QDir().mkpath(outside));
  const auto js = outside + QStringLiteral("/hello-tool.js");
  write_file(js, script_source("Hello Tool", "1.0"));
  answer_confirmation(true, true);
  const auto installed_js = window.install_script_from_file(js);
  CHECK(QFileInfo(installed_js).fileName() == QStringLiteral("hello-tool.js"));
  CHECK(read_file(scope.root + QStringLiteral("/hello-tool.js")) == script_source("Hello Tool", "1.0"));
  CHECK(script_action(window, QStringLiteral("hello-tool.js")) != nullptr);

  const auto package_v1 = outside + QStringLiteral("/suite-1.2.patchyscript");
  write_file(package_v1, zip_of({{"Suite/script.json", manifest("Suite", "1.2")},
                                 {"Suite/suite.js", script_source("Suite Main", "1.2")},
                                 {"Suite/luts/old.cube", QByteArrayLiteral("OLD")}}));
  answer_confirmation(true, true);
  CHECK(!window.install_script_from_file(package_v1).isEmpty());
  CHECK(read_file(scope.root + QStringLiteral("/Suite/luts/old.cube")) == QByteArrayLiteral("OLD"));
  CHECK(script_action(window, QStringLiteral("Suite/suite.js")) != nullptr);
  // A .zip with the same content installs by its contents, as an update.
  const auto package_v2 = outside + QStringLiteral("/suite-1.3.zip");
  write_file(package_v2, zip_of({{"Suite/script.json", manifest("Suite", "1.3")},
                                 {"Suite/suite.js", script_source("Suite Main", "1.3")},
                                 {"Suite/luts/new.cube", QByteArrayLiteral("NEW")}}));
  QString heading;
  answer_confirmation(true, true, [&heading](QDialog& dialog) {
    heading = dialog.findChild<QLabel*>(QStringLiteral("installScriptHeading"))->text();
    CHECK(dialog.findChild<QLabel*>(QStringLiteral("installScriptReplaceNote")) != nullptr);
  });
  CHECK(!window.install_script_from_file(package_v2).isEmpty());
  CHECK(heading == QStringLiteral("Update Suite from 1.2 to 1.3?"));
  CHECK(!QFileInfo::exists(scope.root + QStringLiteral("/Suite/luts/old.cube")));  // replaced whole
  CHECK(read_file(scope.root + QStringLiteral("/Suite/luts/new.cube")) == QByteArrayLiteral("NEW"));
  // No staging or replaced folder stays behind.
  const auto leftovers = QDir(scope.root).entryList({QStringLiteral(".patchy-*")}, QDir::AllEntries | QDir::Hidden);
  CHECK(leftovers.isEmpty());
  // The menu lists both scripts the next time it opens.
  auto* scripts_menu = window.findChild<QMenu*>(QStringLiteral("fileScriptsMenu"));
  CHECK(scripts_menu != nullptr);
  emit scripts_menu->aboutToShow();
  bool listed = false;
  for (auto* action : scripts_menu->actions()) {
    listed = listed || action == script_action(window, QStringLiteral("hello-tool.js"));
  }
  CHECK(listed);
  // A folder an interrupted install left is never scanned.
  write_file(scope.root + QStringLiteral("/.patchy-install-left/ghost.js"), script_source("Ghost"));
  window.rescan_scripts();
  CHECK(script_action(window, QStringLiteral(".patchy-install-left/ghost.js")) == nullptr);
  CHECK(patchy::ui::remove_script_install_leftover(scope.root, scope.root + QStringLiteral("/.patchy-install-left")));
  CHECK(!QFileInfo::exists(scope.root + QStringLiteral("/.patchy-install-left")));
  // The leftover remover refuses anything but its own folders.
  CHECK(!patchy::ui::remove_script_install_leftover(scope.root, scope.root + QStringLiteral("/Suite")));
  CHECK(QFileInfo::exists(scope.root + QStringLiteral("/Suite/suite.js")));
  CHECK(!patchy::ui::remove_script_install_leftover(scope.root, outside));
  CHECK(remove_test_scratch_dir(outside));
}

// A run's patchy.scriptFolder is the folder of the file it started from: what a
// package's script reads its luts/ through.
void ui_script_install_script_folder_finds_package_files() {
  ScriptsFolderScope scope(QStringLiteral("script-folder"));
  write_file(scope.root + QStringLiteral("/Pack/luts/one.cube"), QByteArrayLiteral("LUT"));
  write_file(scope.root + QStringLiteral("/Pack/tool.js"),
             QByteArrayLiteral("var names = patchy.io.listFiles(patchy.scriptFolder + '/luts', '*.cube');\n"
                               "console.log('FOLDER=' + patchy.scriptFolder + ' NAMES=' + names.join(','));\n"));
  patchy::ui::MainWindow window;
  show_window_empty(window);
  auto& host = window.script_engine_host();
  CHECK(host.run_file(scope.root + QStringLiteral("/Pack/tool.js"), {}, /*unattended=*/true));
  scripting_support::wait_for_run_end(host);
  CHECK(!host.last_run_had_error());
  const auto folder = QDir::fromNativeSeparators(QFileInfo(scope.root + QStringLiteral("/Pack")).absoluteFilePath());
  CHECK(scripting_support::backlog_contains(window, QStringLiteral("FOLDER=") + folder + QStringLiteral(" NAMES=one.cube")));
  // A run without a file has no folder.
  CHECK(scripting_support::run_script(window, QStringLiteral("console.log('EMPTY=[' + patchy.scriptFolder + ']');")));
  CHECK(scripting_support::backlog_contains(window, QStringLiteral("EMPTY=[]")));
}

// The download path, without the network: a redirect, the body, the size cap, too many
// redirects, then the whole Install Script from URL flow.
void ui_script_install_downloads_through_a_loopback_server() {
  ScriptsFolderScope scope(QStringLiteral("download"));
  LoopbackServer server;
  const auto package = zip_of({{"Net Tools/script.json", manifest("Net Tools", "2.0")},
                               {"Net Tools/net.js", script_source("Net", "2.0")}});
  server.respond = [&server, &package](const QByteArray& path) {
    if (path == "/start.patchyscript") {
      return LoopbackServer::redirect(server.base() + QStringLiteral("/files/net-tools.patchyscript"));
    }
    if (path == "/files/net-tools.patchyscript") {
      return LoopbackServer::ok(package);
    }
    if (path == "/big.js") {
      return QByteArray("HTTP/1.1 200 OK\r\nContent-Length: 999999999\r\nConnection: close\r\n\r\nxx");
    }
    if (path.startsWith("/loop")) {
      return LoopbackServer::redirect(server.base() + QStringLiteral("/loop") + QString::fromLatin1(path.mid(5)) +
                                      QStringLiteral("x"));
    }
    return QByteArray("HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
  };
  RewriteScope rewrite(server.base());
  {
    patchy::ui::ScriptInstallDownload download;
    qint64 last_progress = 0;
    QObject::connect(&download, &patchy::ui::ScriptInstallDownload::progress, &download,
                     [&last_progress](qint64 received, qint64) { last_progress = received; });
    download.start(QUrl(QStringLiteral("https://example.com/start.patchyscript")), 1024 * 1024);
    CHECK(wait_for(download));
    CHECK(download.error().isEmpty() && download.bytes() == package);
    CHECK(download.final_url().path().endsWith(QStringLiteral("/net-tools.patchyscript")));
    CHECK(last_progress == package.size());
  }
  {
    patchy::ui::ScriptInstallDownload download;
    download.start(QUrl(QStringLiteral("https://example.com/big.js")), 1024 * 1024);
    CHECK(wait_for(download));
    CHECK(download.bytes().isEmpty() && download.error().contains(QStringLiteral("larger than 1 MB")));
  }
  {
    patchy::ui::ScriptInstallDownload download;
    download.start(QUrl(QStringLiteral("https://example.com/loop")), 1024 * 1024);
    CHECK(wait_for(download));
    CHECK(download.error().contains(QStringLiteral("redirected too many times")));
  }
  {
    patchy::ui::ScriptInstallDownload download;
    download.start(QUrl(QStringLiteral("https://example.com/missing.js")), 1024 * 1024);
    CHECK(wait_for(download));
    CHECK(download.error().contains(QStringLiteral("404")));
  }
  // The whole flow from the menu command: an http address is refused in the dialog,
  // then the https one downloads, shows its package and installs it.
  patchy::ui::MainWindow window;
  show_window_empty(window);
  QString refused;
  when_dialog_visible(QStringLiteral("installScriptUrlDialog"), [&refused](QDialog& dialog) {
    auto* edit = dialog.findChild<QLineEdit*>(QStringLiteral("installScriptUrlEdit"));
    auto* download = dialog.findChild<QPushButton*>(QStringLiteral("installScriptUrlDownloadButton"));
    edit->setText(QStringLiteral("http://example.com/start.patchyscript"));
    download->click();
    refused = dialog.findChild<QLabel*>(QStringLiteral("installScriptUrlMessage"))->text();
    edit->setText(QStringLiteral("https://example.com/start.patchyscript"));
    download->click();
  });
  QString source;
  answer_confirmation(true, true, [&source](QDialog& dialog) {
    source = dialog.findChild<QLabel*>(QStringLiteral("installScriptSource"))->text();
  });
  const auto installed = window.install_script_from_url();
  CHECK(refused.contains(QStringLiteral("https://")));
  CHECK(source.contains(QStringLiteral("https://example.com/start.patchyscript")));
  CHECK(QFileInfo(installed).fileName() == QStringLiteral("Net Tools"));
  CHECK(read_file(scope.root + QStringLiteral("/Net Tools/net.js")) == script_source("Net", "2.0"));
  CHECK(script_action(window, QStringLiteral("Net Tools/net.js")) != nullptr);
}

// @homepage: http and https only, a link on the author name where it can be clicked,
// the name and address plain text.
void ui_script_install_author_homepage_links() {
  const auto linked = patchy::ui::parse_script_metadata(
      QStringLiteral("// @author A <i>B</i>\n// @homepage https://example.com/a?b=1&c=2\n// @version 1.2\n"));
  CHECK(linked.homepage.startsWith(QStringLiteral("https://example.com/a")) && linked.warnings.isEmpty());
  CHECK(linked.version == QStringLiteral("1.2"));
  for (const auto* refused : {"javascript:alert(1)", "file:///C:/x", "ftp://example.com/", "garbage", "http://",
                              "https://user:pw@example.com/"}) {
    const auto meta = patchy::ui::parse_script_metadata(QStringLiteral("// @homepage ") + QString::fromUtf8(refused));
    CHECK(meta.homepage.isEmpty());
    CHECK(meta.warnings.size() == 1 && meta.warnings.front().contains(QStringLiteral("@homepage")));
  }
  CHECK(patchy::ui::parse_script_metadata(QStringLiteral("// @minPatchyVersion soon")).warnings.size() == 1);

  // The label: an escaped link to the address, the address as its tooltip, and a click
  // opens exactly that address.
  QLabel label;
  patchy::ui::set_author_link_label(label, QStringLiteral("by %1"), QStringLiteral("A <i>B</i> & co"),
                                    patchy::ui::homepage_url(QStringLiteral("https://example.com/page")));
  CHECK(label.text().contains(QStringLiteral("href=\"https://example.com/page\"")));
  CHECK(label.text().contains(QStringLiteral("A &lt;i&gt;B&lt;/i&gt; &amp; co")));
  CHECK(!label.text().contains(QStringLiteral("<i>")));
  CHECK(!label.text().contains(QStringLiteral("@link_text")));  // the theme's link color, resolved
  CHECK(label.toolTip() == QStringLiteral("https://example.com/page"));
  QUrl opened;
  patchy::ui::set_author_link_opener_for_testing([&opened](const QUrl& url) { opened = url; });
  emit label.linkActivated(QStringLiteral("https://elsewhere.example/"));
  patchy::ui::set_author_link_opener_for_testing({});
  CHECK(opened == QUrl(QStringLiteral("https://example.com/page")));
  patchy::ui::set_author_link_label(label, QStringLiteral("by %1"), QStringLiteral("Plain"), QUrl());
  CHECK(!label.text().contains(QStringLiteral("href")) && label.toolTip().isEmpty());

  // The install dialog links script.json's homepage.
  const auto plan = plan_of(zip_of({{"script.json", manifest("Linked", "1", ", \"homepage\": \"https://example.com/l\"")},
                                    {"l.js", script_source("L")}}),
                            QStringLiteral("l.zip"));
  bool shown = false;
  answer_confirmation(false, false, [&shown](QDialog& dialog) {
    auto* author = dialog.findChild<QLabel*>(QStringLiteral("installScriptAuthorLink0"));
    shown = author != nullptr && author->text().contains(QStringLiteral("href=\"https://example.com/l\"")) &&
            author->text().contains(QStringLiteral("Pack Author")) &&
            author->toolTip() == QStringLiteral("https://example.com/l");
  });
  ScriptsFolderScope scope(QStringLiteral("homepage"));
  CHECK(!patchy::ui::request_script_install_confirmation(nullptr, plan, patchy::ui::script_install_target(plan, scope.root)));
  CHECK(shown);
  // The scan and patchy.scripts carry it too.
  write_file(scope.root + QStringLiteral("/linked.js"),
             QByteArrayLiteral("// @author Someone\n// @homepage https://example.com/someone\nconsole.log(1);\n"));
  const auto scan = patchy::ui::scan_scripts(QString(), scope.root);
  CHECK(!scan.user.empty() && scan.user.front().homepage == QStringLiteral("https://example.com/someone"));
}

// A dropped .patchyscript opens the install dialog; a dropped .zip still goes to fonts.
void ui_script_install_drop_routes_patchyscript_and_zip() {
  ScriptsFolderScope scope(QStringLiteral("drop"));
  const auto sources = QDir(scope.root).absoluteFilePath(QStringLiteral("../drop-sources"));
  CHECK(QDir().mkpath(sources));
  const auto package = sources + QStringLiteral("/dropped.patchyscript");
  write_file(package, zip_of({{"Dropped/d.js", script_source("Dropped")}}));
  const auto zip = sources + QStringLiteral("/dropped.zip");
  write_file(zip, zip_of({{"Dropped/d.js", script_source("Dropped")}}));
  patchy::ui::MainWindow window;
  show_window_empty(window);
  const auto drop = [&window](const QString& path) {
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(path)});
    const Qt::DropActions actions = Qt::CopyAction;
    const QPoint position(window.width() / 2, window.height() / 2);
    QDragEnterEvent enter(drag_event_position(position), actions, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&window, &enter);
    QDropEvent event(QPointF(position), actions, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&window, &event);
    return enter.isAccepted() && event.isAccepted();
  };
  bool asked = false;
  answer_confirmation(false, false, [&asked](QDialog& dialog) {
    asked = dialog.findChild<QLabel*>(QStringLiteral("installScriptHeading"))->text() == QStringLiteral("Install Dropped?");
  });
  CHECK(drop(package));
  CHECK(process_events_until([&asked] { return asked; }, 5000));
  CHECK(!QFileInfo::exists(scope.root + QStringLiteral("/Dropped")));
  // The zip: no install dialog, the font drop's answer instead.
  bool wrong_dialog = false;
  QTimer probe;
  QObject::connect(&probe, &QTimer::timeout, &probe, [&wrong_dialog] {
    if (auto* dialog = find_top_level_dialog(QStringLiteral("installScriptDialog")); dialog != nullptr) {
      wrong_dialog = true;
      dialog->reject();
    }
  });
  probe.start(10);
  CHECK(drop(zip));
  CHECK(process_events_until(
      [&window] { return window.statusBar()->currentMessage().contains(QStringLiteral("No fonts found")); }, 5000));
  probe.stop();
  CHECK(!wrong_dialog);
  CHECK(remove_test_scratch_dir(sources));
}

// A double-clicked .patchyscript (the command line, single-instance forwarding and the
// macOS open event all reach open_command_line_files) opens the install dialog with the
// risk box unticked, one dialog per package in order; Cancel writes nothing; a .psd in the
// same request still opens as a document. The packages sit in a Unicode folder.
void ui_script_install_forwarded_packages_open_the_install_dialog() {
  ScriptsFolderScope scope(QStringLiteral("forwarded"));
  const auto dir_name = patchy::ui::to_qstring(std::filesystem::path(patchy::test::kUnicodeDirName));
  const auto sources = QDir(scope.root).absoluteFilePath(QStringLiteral("../forwarded-sources/") + dir_name);
  CHECK(QDir().mkpath(sources));
  const auto stem = patchy::ui::to_qstring(std::filesystem::path(patchy::test::kUnicodePathStems.front()));
  const auto first = sources + QLatin1Char('/') + stem + QStringLiteral(".patchyscript");
  write_file(first, zip_of({{"First/f.js", script_source("First")}}));
  const auto second = sources + QStringLiteral("/Second.PatchyScript");
  write_file(second, zip_of({{"Second/s.js", script_source("Second")}}));
  const auto document = sources + QStringLiteral("/forwarded.psd");
  {
    patchy::Document psd(8, 6, patchy::PixelFormat::rgba8());
    psd.add_pixel_layer("Paint", solid_pixels(8, 6, patchy::PixelFormat::rgba8(), QColor(200, 40, 40)));
    patchy::psd::DocumentIo::write_layered_rgb8_file(psd, patchy::ui::to_filesystem_path(document));
  }
  const auto before = listing(scope.root);
  patchy::ui::MainWindow window;
  show_window_empty(window);
  const auto sessions_before = MainWindowTestAccess::session_count(window);

  // Each dialog as it shows: its heading, the box unticked and Install disabled, then
  // ticked (Install enabled) and Cancel.
  QStringList asked;
  QTimer probe;
  QObject::connect(&probe, &QTimer::timeout, &probe, [&asked] {
    auto* dialog = find_top_level_dialog(QStringLiteral("installScriptDialog"));
    if (dialog == nullptr || !dialog->isVisible()) {
      return;
    }
    auto* heading = dialog->findChild<QLabel*>(QStringLiteral("installScriptHeading"));
    auto* trust = dialog->findChild<QCheckBox*>(QStringLiteral("installScriptTrustCheckBox"));
    auto* install = dialog->findChild<QPushButton*>(QStringLiteral("installScriptInstallButton"));
    CHECK(heading != nullptr && trust != nullptr && install != nullptr);
    if (heading == nullptr || trust == nullptr || install == nullptr) {
      dialog->reject();
      return;
    }
    asked << heading->text();
    CHECK(!trust->isChecked());
    CHECK(!install->isEnabled());
    trust->setChecked(true);
    CHECK(install->isEnabled());
    dialog->reject();
  });
  probe.start(10);
  window.activate_for_second_instance({first, document, second, first});
  probe.stop();
  CHECK(asked == (QStringList{QStringLiteral("Install First?"), QStringLiteral("Install Second?")}));
  CHECK(listing(scope.root) == before);
  CHECK(MainWindowTestAccess::session_count(window) == sessions_before + 1);
  CHECK(QFileInfo(MainWindowTestAccess::active_session_path(window)).fileName() == QStringLiteral("forwarded.psd"));

  // Ticked and Install: the package lands in the user scripts folder.
  answer_confirmation(true, true);
  window.open_command_line_files({second});
  CHECK(QFileInfo(scope.root + QStringLiteral("/Second/s.js")).isFile());
  CHECK(MainWindowTestAccess::session_count(window) == sessions_before + 1);
  CHECK(remove_test_scratch_dir(QDir(scope.root).absoluteFilePath(QStringLiteral("../forwarded-sources"))));
}

// Unicode everywhere: the scripts folder, the picked file and the package's folder and
// file names.
void ui_script_install_unicode_paths() {
  const auto dir_name = patchy::ui::to_qstring(std::filesystem::path(patchy::test::kUnicodeDirName));
  ScriptsFolderScope scope(QStringLiteral("unicode/") + dir_name);
  const auto sources = QDir(scope.root).absoluteFilePath(QStringLiteral("../unicode-sources"));
  CHECK(QDir().mkpath(sources));
  patchy::ui::MainWindow window;
  show_window_empty(window);
  for (const auto stem_view : patchy::test::kUnicodePathStems) {
    const auto stem = patchy::ui::to_qstring(std::filesystem::path(stem_view));
    const auto path = sources + QLatin1Char('/') + stem + QStringLiteral(".js");
    write_file(path, script_source("Unicode"));
    answer_confirmation(true, true);
    const auto installed = window.install_script_from_file(path);
    CHECK(!installed.isEmpty() && QFileInfo(installed).isFile());
    CHECK(read_file(installed) == script_source("Unicode"));
  }
  const auto package_name = QStringLiteral("caf\u00E9 \u30C6\u30B9\u30C8");
  const auto package = sources + QLatin1Char('/') + package_name + QStringLiteral(".patchyscript");
  write_file(package, zip_of({{(package_name + QStringLiteral("/\u305B\u3059.js")).toStdString(), script_source("S")},
                              {(package_name + QStringLiteral("/luts/\u00E9.cube")).toStdString(), QByteArrayLiteral("L")}}));
  answer_confirmation(true, true);
  const auto installed = window.install_script_from_file(package);
  CHECK(QFileInfo(installed).fileName() == package_name);
  CHECK(read_file(installed + QStringLiteral("/luts/\u00E9.cube")) == QByteArrayLiteral("L"));
  CHECK(script_action(window, package_name + QStringLiteral("/\u305B\u3059.js")) != nullptr);
  CHECK(remove_test_scratch_dir(sources));
}


// Card shots (desk card local-094): the address dialog, a first install with the risk
// box unticked, an update, the older-version warning, the Script Manager's author link
// and File > Scripts after the installs. Sources are web addresses, so no local path
// shows.
void ui_script_install_capture_shots() {
  ScriptsFolderScope scope(QStringLiteral("shots"));
  patchy::ui::MainWindow window;
  show_window(window);
  when_dialog_visible(QStringLiteral("installScriptUrlDialog"), [](QDialog& dialog) {
    dialog.findChild<QLineEdit*>(QStringLiteral("installScriptUrlEdit"))
        ->setText(QStringLiteral("https://github.com/someone/patchy-scripts/blob/main/version-demo.patchyscript"));
    QApplication::processEvents();
    (void)capture_widget_artifact("script-install-url-dialog", dialog);
    dialog.reject();
  });
  require_action(window, "fileInstallScriptFromUrlAction")->trigger();
  QApplication::processEvents();
  const auto demo = [](const char* version) {
    return zip_of({{"script.json", QByteArray("{\"name\": \"Version Demo\", \"version\": \"") + version +
                                       "\", \"author\": \"Jane Doe\", \"homepage\": \"https://example.com/jane\", "
                                       "\"description\": \"Says which version is installed.\"}"},
                   {"version-demo.js", QByteArray("// @name Version Demo\n// @author Jane Doe\n"
                                                  "// @homepage https://example.com/jane\n// @version ") +
                                           version + "\n// @description Says which version is installed.\n"
                                                     "app.alert('Version Demo');\n"},
                   {"luts/warm.cube", QByteArray(2048, 'x')}});
  };
  const auto source = [](const char* version) {
    return QStringLiteral("https://example.com/version-demo-%1.patchyscript").arg(QString::fromLatin1(version));
  };
  const auto confirm = [&](const char* version, const char* shot, bool install) {
    const auto inspection =
        patchy::ui::inspect_script_install(demo(version), QStringLiteral("version-demo.patchyscript"), source(version));
    CHECK(inspection.plan.has_value());
    if (!inspection.plan) {
      return;
    }
    answer_confirmation(install, install, [shot](QDialog& dialog) {
      QApplication::processEvents();
      (void)capture_widget_artifact(shot, dialog);
    });
    if (patchy::ui::request_script_install_confirmation(
            &window, *inspection.plan, patchy::ui::script_install_target(*inspection.plan, scope.root))) {
      QString error;
      CHECK(patchy::ui::install_script_plan(*inspection.plan, scope.root, &error));
      window.rescan_scripts();
    }
  };
  confirm("1.2", "script-install-confirm-new", true);
  confirm("1.3", "script-install-confirm-update", true);
  confirm("1.2", "script-install-confirm-older", false);
  // The Script Manager with the installed script loaded: the author link in the toolbar.
  // It runs in its own non-modal loop, so it is driven from inside that loop.
  const auto installed_script = scope.root + QStringLiteral("/Version Demo/version-demo.js");
  bool managed = false;
  when_dialog_visible(QStringLiteral("scriptEditorDialog"), [&](QDialog& manager) {
    if (auto* editor = qobject_cast<patchy::ui::ScriptEditorDialog*>(&manager); editor != nullptr) {
      editor->open_script(installed_script);
    }
    QApplication::processEvents();
    auto* author = manager.findChild<QLabel*>(QStringLiteral("scriptEditorAuthorLabel"));
    managed = author != nullptr && author->isVisible() && author->text().contains(QStringLiteral("example.com/jane"));
    (void)capture_widget_artifact("script-install-manager-author-link", manager);
    manager.close();
  });
  require_action(window, "fileScriptEditorAction")->trigger();
  QApplication::processEvents();
  CHECK(managed);
  auto* scripts_menu = window.findChild<QMenu*>(QStringLiteral("fileScriptsMenu"));
  CHECK(scripts_menu != nullptr);
  if (scripts_menu != nullptr) {
    scripts_menu->popup(QPoint(0, 0));
    QApplication::processEvents();
    (void)capture_widget_artifact("script-install-scripts-menu", *scripts_menu);
    scripts_menu->hide();
  }

  // Card local-096: a double-clicked 1.4 (what a file manager hands Patchy, through
  // single-instance forwarding) opens the update confirmation over the window. The From
  // line shows a sample Downloads path so no test folder appears in the shot.
  const auto forwarded_dir = QDir(scope.root).absoluteFilePath(QStringLiteral("../shots-forwarded"));
  const auto forwarded = forwarded_dir + QStringLiteral("/version-demo-1.4.patchyscript");
  write_file(forwarded, demo("1.4"));
  bool shot = false;
  when_dialog_visible(QStringLiteral("installScriptDialog"), [&](QDialog& dialog) {
    if (auto* source_line = dialog.findChild<QLabel*>(QStringLiteral("installScriptSource")); source_line != nullptr) {
      CHECK(source_line->text().endsWith(QStringLiteral("version-demo-1.4.patchyscript")));
      source_line->setText(QStringLiteral("From: C:\\Users\\you\\Downloads\\version-demo-1.4.patchyscript"));
    }
    QApplication::processEvents();
    const auto dialog_image = capture_widget_artifact("script-install-forwarded-dialog", dialog);
    auto composite = capture_widget_artifact("script-install-forwarded-window", window);
    if (!composite.isNull() && !dialog_image.isNull()) {
      QPainter painter(&composite);
      painter.drawImage(QPoint((composite.width() - dialog_image.width()) / 2,
                               (composite.height() - dialog_image.height()) / 2),
                        dialog_image);
      painter.end();
      save_image_artifact("script-install-forwarded-over-window", composite);
    }
    shot = true;
    dialog.reject();
  });
  window.activate_for_second_instance({forwarded});
  CHECK(shot);
  CHECK(remove_test_scratch_dir(forwarded_dir));
}

}  // namespace

std::vector<patchy::test::TestCase> script_install_tests() {
  return {
      {"ui_script_install_url_is_https_only_and_rewrites_github_links",
       ui_script_install_url_is_https_only_and_rewrites_github_links},
      {"ui_script_install_detects_scripts_and_packages_by_content",
       ui_script_install_detects_scripts_and_packages_by_content},
      {"ui_script_install_refuses_unsafe_zip_entries_and_limits", ui_script_install_refuses_unsafe_zip_entries_and_limits},
      {"ui_script_install_package_layouts_and_names", ui_script_install_package_layouts_and_names},
      {"ui_script_install_compares_versions_with_what_is_installed",
       ui_script_install_compares_versions_with_what_is_installed},
      {"ui_script_install_dialog_states_each_version_case", ui_script_install_dialog_states_each_version_case},
      {"ui_script_install_dialog_asks_for_the_risks_every_time", ui_script_install_dialog_asks_for_the_risks_every_time},
      {"ui_script_install_cancel_at_any_step_writes_nothing", ui_script_install_cancel_at_any_step_writes_nothing},
      {"ui_script_install_from_file_installs_and_refreshes_the_menu",
       ui_script_install_from_file_installs_and_refreshes_the_menu},
      {"ui_script_install_script_folder_finds_package_files", ui_script_install_script_folder_finds_package_files},
      {"ui_script_install_downloads_through_a_loopback_server", ui_script_install_downloads_through_a_loopback_server},
      {"ui_script_install_author_homepage_links", ui_script_install_author_homepage_links},
      {"ui_script_install_drop_routes_patchyscript_and_zip", ui_script_install_drop_routes_patchyscript_and_zip},
      {"ui_script_install_forwarded_packages_open_the_install_dialog",
       ui_script_install_forwarded_packages_open_the_install_dialog},
      {"ui_script_install_unicode_paths", ui_script_install_unicode_paths},
      {"ui_script_install_capture_shots", ui_script_install_capture_shots},
  };
}
