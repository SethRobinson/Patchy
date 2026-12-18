#include "ui/open_font_download_dialog.hpp"

#include "ui/app_settings.hpp"
#include "ui/dialog_utils.hpp"
#include "ui/open_font_download.hpp"
#include "ui/theme_qss.hpp"
#include "ui/user_fonts.hpp"

#include <QCheckBox>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileInfo>
#include <QFrame>
#include <QGridLayout>
#include <QLabel>
#include <QLocale>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

namespace patchy::ui {
namespace {

using open_fonts::DownloadFailure;
using open_fonts::DownloadState;
using open_fonts::InstallFailure;
using open_fonts::InstallState;

// Whether the window's "Also install for all apps" box starts ticked. Off until the user ticks it.
const QString kInstallForAllAppsKey = QStringLiteral("openFonts/installForAllApps");

constexpr int kNameColumn = 0;
constexpr int kSizeColumn = 1;
constexpr int kLicenseColumn = 2;
constexpr int kStatusColumn = 3;
constexpr int kInstallColumn = 4;
constexpr int kColumnCount = 5;
constexpr int kRowsWithoutScrolling = 7;

OpenFontLinkOpener& link_opener() {
  static OpenFontLinkOpener opener;
  return opener;
}

QString size_text(qint64 bytes) { return QLocale().formattedDataSize(bytes, 1, QLocale::DataSizeTraditionalFormat); }

QString failure_text(DownloadFailure failure) {
  switch (failure) {
    case DownloadFailure::connection:
      //: Download Fonts window, beside a font that could not be downloaded.
      return QObject::tr("No connection. Check your internet connection.");
    case DownloadFailure::unavailable:
      //: Download Fonts window, beside a font that could not be downloaded: the server does not have the file.
      return QObject::tr("The font is not at its address right now.");
    case DownloadFailure::damaged:
      //: Download Fonts window, beside a font that could not be downloaded: the bytes that arrived are wrong.
      return QObject::tr("The download was damaged and was not kept.");
    case DownloadFailure::disk:
      //: Download Fonts window, beside a font that could not be downloaded.
      return QObject::tr("The font could not be saved. Check the free disk space.");
    case DownloadFailure::not_loaded:
      //: Download Fonts window, beside a font that was downloaded but could not be used.
      return QObject::tr("This computer could not load the font.");
    case DownloadFailure::none:
      break;
  }
  return {};
}

// The license text saved beside an added font, else the address it is published at.
QUrl license_url(const open_fonts::CatalogFamily& family) {
  const auto folder = user_fonts::open_font_folder_path(family.folder);
  const auto saved = folder + QLatin1Char('/') + family.license_file.name;
  return !folder.isEmpty() && QFileInfo(saved).isFile() ? QUrl::fromLocalFile(saved) : family.license_file.url;
}

QString intro_text(bool install_for_all_apps) {
  return install_for_all_apps
             //: Download Fonts window, first line, while "Also install for all apps" is ticked.
             ? QObject::tr("These free fonts come from Google Fonts. They are added to Patchy and installed for "
                           "your other programs too.")
             : QObject::tr("These free fonts come from Google Fonts. They are added to Patchy only, not to "
                           "your other programs.");
}

// What the window says beside a font that was added to Patchy, by what became of its install for
// the other programs.
QString added_text(const open_fonts::FontInstallResult& install) {
  switch (install.state) {
    case InstallState::none:
      break;
    case InstallState::installed:
      //: Download Fonts window, beside a font that was downloaded and also installed for the user's other programs.
      return QObject::tr("Added to Patchy and installed for all apps");
    case InstallState::already_installed:
      //: Download Fonts window, beside a downloaded font that the user's other programs had already.
      return QObject::tr("Added to Patchy. It was already installed for all apps.");
    case InstallState::failed:
      switch (install.failure) {
        case InstallFailure::name_taken:
          //: Download Fonts window, beside a downloaded font that was not installed for other programs: the user's fonts folder holds another font under the same file name, which is left alone.
          return QObject::tr("Added to Patchy only. A different font file with the same name is already installed.");
        case InstallFailure::not_registered:
          //: Download Fonts window, beside a downloaded font that was not installed for other programs.
          return QObject::tr("Added to Patchy only. Your system did not accept the font.");
        case InstallFailure::disk:
        case InstallFailure::none:
          break;
      }
      //: Download Fonts window, beside a downloaded font that was not installed for other programs.
      return QObject::tr("Added to Patchy only. The font could not be copied to your fonts folder.");
  }
  //: Download Fonts window, beside a font that was downloaded and can be used now.
  return QObject::tr("Added to Patchy");
}

bool installed_for_all_apps(const open_fonts::FontInstallResult& install) {
  return install.state == InstallState::installed || install.state == InstallState::already_installed;
}

// What the system's own font installer opens: the font, or the folder of a family with several
// files. The button stays for a font that was added to Patchy only.
QUrl install_url(const open_fonts::CatalogFamily& family) {
  const auto folder = user_fonts::open_font_folder_path(family.folder);
  return QUrl::fromLocalFile(family.fonts.size() == 1U ? folder + QLatin1Char('/') + family.fonts.front().name
                                                       : folder);
}

// Cancel, Escape and the window's close button all come through reject(): a running download stops
// and the window stays open on what was added so far; with nothing running it closes.
class DownloadFontsDialog final : public QDialog {
public:
  using QDialog::QDialog;
  std::function<bool()> stop_running;

  void reject() override {
    if (!stop_running || !stop_running()) {
      QDialog::reject();
    }
  }
};

}  // namespace

QString font_download_failure_text(ModelDownloadFailure failure) {
  switch (failure) {
    case ModelDownloadFailure::connection:
      return failure_text(DownloadFailure::connection);
    case ModelDownloadFailure::damaged:
      return failure_text(DownloadFailure::damaged);
    case ModelDownloadFailure::unavailable:
      //: Find Matching Font: the list of Google Fonts could not be downloaded, the server does not have the file.
      return QObject::tr("The list is not at its address right now.");
    case ModelDownloadFailure::disk:
      //: Find Matching Font: the list of Google Fonts could not be downloaded.
      return QObject::tr("The list could not be saved. Check the free disk space.");
    case ModelDownloadFailure::none:
      break;
  }
  return {};
}

QString open_font_link_problem(const QUrl& url) {
  if (link_opener() ? link_opener()(url) : QDesktopServices::openUrl(url)) {
    return {};
  }
  //: The system has no program for a license text, a font or a folder. %1 is its path or web address.
  return QObject::tr("This computer could not open %1.")
      .arg(url.isLocalFile() ? QDir::toNativeSeparators(url.toLocalFile()) : url.toString());
}

void set_open_font_link_opener_for_testing(OpenFontLinkOpener opener) { link_opener() = std::move(opener); }

int run_open_font_download_dialog(QWidget* parent, const std::vector<OpenFontOffer>& offers,
                                  OpenFontDownloadStart start) {
  DownloadFontsDialog dialog(parent);
  dialog.setObjectName(QStringLiteral("openFontDownloadDialog"));
  dialog.setWindowTitle(QObject::tr("Download Fonts"));
  auto* layout = new QVBoxLayout(&dialog);

  // Installing for the other programs is offered where Patchy can do it (ui/open_font_install.hpp).
  const bool can_install = open_fonts::font_install_target().has_value();
  const bool install_at_start = can_install && app_settings().value(kInstallForAllAppsKey, false).toBool();
  auto* intro = new QLabel(intro_text(install_at_start), &dialog);
  intro->setObjectName(QStringLiteral("openFontIntroLabel"));
  intro->setWordWrap(true);
  layout->addWidget(intro);

  std::vector<open_fonts::CatalogFamily> families;
  families.reserve(offers.size());
  for (const auto& offer : offers) {
    families.push_back(offer.family);
  }
  open_fonts::FontDownloader downloader(std::move(families));

  struct Row {
    QCheckBox* pick;
    QPushButton* license;
    QLabel* status;
    QPushButton* install;
  };
  std::vector<Row> rows;
  auto* summary = new QLabel(&dialog);
  const auto open_or_say = [summary](const QUrl& url) {
    if (const auto problem = open_font_link_problem(url); !problem.isEmpty()) {
      summary->setText(problem);
    }
  };
  auto* rows_widget = new QWidget;
  rows_widget->setObjectName(QStringLiteral("openFontRows"));
  auto* grid = new QGridLayout(rows_widget);
  grid->setContentsMargins(0, 0, 0, 0);
  grid->setHorizontalSpacing(14);
  grid->setVerticalSpacing(2);
  grid->setColumnStretch(kStatusColumn, 1);
  for (const auto& offer : offers) {
    const auto index = static_cast<int>(rows.size());
    const auto grid_row = index * 3;
    if (index > 0) {
      auto* divider = new QFrame(rows_widget);
      divider->setObjectName(QStringLiteral("openFontRowDivider"));
      divider->setFrameShape(QFrame::HLine);
      divider->setFrameShadow(QFrame::Plain);
      grid->addWidget(divider, grid_row - 1, 0, 1, kColumnCount, Qt::AlignVCenter);
      grid->setRowMinimumHeight(grid_row - 1, 9);
    }
    Row row{};
    // A font's name is data: an ampersand in it is never a shortcut mark.
    row.pick = new QCheckBox(QString(offer.family.family).replace(QLatin1Char('&'), QLatin1String("&&")), rows_widget);
    row.pick->setObjectName(QStringLiteral("openFontPick%1").arg(index));
    row.pick->setFont(offset_font(row.pick->font(), 0, true));
    row.pick->setChecked(true);
    grid->addWidget(row.pick, grid_row, kNameColumn, Qt::AlignVCenter);
    auto* size = new QLabel(size_text(offer.family.font_bytes()), rows_widget);
    size->setObjectName(QStringLiteral("openFontSize%1").arg(index));
    grid->addWidget(size, grid_row, kSizeColumn, Qt::AlignRight | Qt::AlignVCenter);
    row.license = new QPushButton(open_fonts::license_tag(offer.family.license), rows_widget);
    row.license->setObjectName(QStringLiteral("openFontLicense%1").arg(index));
    row.license->setProperty("patchyLicenseTag", true);
    row.license->setAutoDefault(false);
    // The rows' buttons all read the same: a screen reader says whose they are.
    row.license->setAccessibleName(offer.family.family + QStringLiteral(": ") + row.license->text());
    row.license->setCursor(Qt::PointingHandCursor);
    //: Tooltip of a font's license tag. %1 is the license's name, for example SIL Open Font License 1.1.
    row.license->setToolTip(QObject::tr("%1. Click to read it.").arg(open_fonts::license_name(offer.family.license)));
    QObject::connect(row.license, &QPushButton::clicked, &dialog,
                     [open_or_say, family = offer.family] { open_or_say(license_url(family)); });
    grid->addWidget(row.license, grid_row, kLicenseColumn, Qt::AlignVCenter);
    row.status = new QLabel(rows_widget);
    row.status->setObjectName(QStringLiteral("openFontStatus%1").arg(index));
    row.status->setTextFormat(Qt::PlainText);
    row.status->setWordWrap(true);
    row.status->setMinimumWidth(170);
    grid->addWidget(row.status, grid_row, kStatusColumn, Qt::AlignVCenter);
    //: Button beside a font that was added to Patchy only: opens the system's own font installer, so other programs can use the font too.
    row.install = new QPushButton(QObject::tr("Install for All Apps..."), rows_widget);
    row.install->setObjectName(QStringLiteral("openFontInstall%1").arg(index));
    row.install->setAutoDefault(false);
    row.install->setAccessibleName(offer.family.family + QStringLiteral(": ") + row.install->text());
    row.install->setToolTip(
        offer.family.fonts.size() == 1U
            ? QObject::tr("Opens the font in your system's font installer.")
            : QObject::tr("Opens the folder with this font's files. Select the font files (.ttf or .otf), then "
                          "install them with your system's own command."));
    auto kept = row.install->sizePolicy();
    kept.setRetainSizeWhenHidden(true);
    row.install->setSizePolicy(kept);
    row.install->hide();
    QObject::connect(row.install, &QPushButton::clicked, &dialog,
                     [open_or_say, family = offer.family] { open_or_say(install_url(family)); });
    grid->addWidget(row.install, grid_row, kInstallColumn, Qt::AlignVCenter);
    if (!offer.reason.isEmpty()) {
      auto* reason = new QLabel(offer.reason, rows_widget);
      reason->setObjectName(QStringLiteral("openFontReason%1").arg(index));
      reason->setProperty("patchyOpenFontReason", true);
      reason->setTextFormat(Qt::PlainText);
      grid->addWidget(reason, grid_row + 1, 0, 1, kColumnCount, Qt::AlignTop);
    }
    rows.push_back(row);
  }
  auto* scroll = new QScrollArea(&dialog);
  scroll->setObjectName(QStringLiteral("openFontScroll"));
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  scroll->setWidget(rows_widget);
  layout->addWidget(scroll, 1);

  //: Tick box of the Download Fonts window, above its Download Fonts button.
  auto* install_check = new QCheckBox(QObject::tr("Also install for all apps"), &dialog);
  install_check->setObjectName(QStringLiteral("openFontInstallForAllAppsCheck"));
  install_check->setToolTip(QObject::tr("Also copies each downloaded font into your own fonts folder, so your other "
                                        "programs can use it. No administrator rights are needed."));
  install_check->setChecked(install_at_start);
  install_check->setVisible(can_install);
  layout->addWidget(install_check);

  summary->setObjectName(QStringLiteral("openFontSummaryLabel"));
  summary->setWordWrap(true);
  layout->addWidget(summary);

  auto* buttons = new QDialogButtonBox(&dialog);
  auto* download_button = new QPushButton(&dialog);
  download_button->setObjectName(QStringLiteral("openFontDownloadButton"));
  buttons->addButton(download_button, QDialogButtonBox::ActionRole);
  auto* close_button = new QPushButton(QObject::tr("Cancel"), &dialog);
  close_button->setObjectName(QStringLiteral("openFontCloseButton"));
  close_button->setAutoDefault(false);
  buttons->addButton(close_button, QDialogButtonBox::RejectRole);
  layout->addWidget(buttons);

  bool started = false;
  bool retrying = false;
  const auto count = [&downloader](DownloadState state) {
    return static_cast<int>(
        std::ranges::count(downloader.downloads(), state, &open_fonts::FamilyDownload::state));
  };
  const auto refresh_row = [&](std::size_t index) {
    const auto& download = downloader.downloads()[index];
    auto& row = rows[index];
    QString status;
    switch (download.state) {
      case DownloadState::waiting:
        if (started && row.pick->isChecked()) {
          //: Download Fonts window, beside a font whose download has not started yet.
          status = QObject::tr("Waiting");
        }
        break;
      case DownloadState::downloading: {
        const auto total = download.family.font_bytes() + download.family.license_file.size;
        //: Download Fonts window, beside a font being downloaded. %1 is a number from 0 to 100.
        status = QObject::tr("Downloading: %1%").arg(total > 0 ? download.received * 100 / total : 0);
        break;
      }
      case DownloadState::added:
        status = added_text(download.install);
        break;
      case DownloadState::failed:
        status = failure_text(download.failure);
        break;
      case DownloadState::cancelled:
        //: Download Fonts window, beside a font whose download the user stopped.
        status = QObject::tr("Cancelled");
        break;
    }
    if (row.status->text() != status) {
      row.status->setText(status);
    }
    row.status->setToolTip(download.state == DownloadState::failed  ? download.error
                           : download.state == DownloadState::added ? download.install.error
                                                                    : QString());
    row.install->setVisible(download.state == DownloadState::added && !installed_for_all_apps(download.install));
  };
  const auto refresh = [&] {
    const bool running = downloader.running();
    for (std::size_t i = 0; i < rows.size(); ++i) {
      refresh_row(i);
      // The picks are settled now. Not disabled: the names of the added fonts would look unavailable.
      rows[i].pick->setAttribute(Qt::WA_TransparentForMouseEvents, started);
      rows[i].pick->setFocusPolicy(started ? Qt::NoFocus : Qt::StrongFocus);
    }
    const auto added = count(DownloadState::added);
    const auto failed = count(DownloadState::failed) + count(DownloadState::cancelled);
    // The choice is settled with the first click on Download Fonts.
    install_check->setEnabled(!started);
    if (!started) {
      qint64 bytes = 0;
      int picked = 0;
      for (std::size_t i = 0; i < rows.size(); ++i) {
        if (rows[i].pick->isChecked()) {
          ++picked;
          bytes += offers[i].family.font_bytes();
        }
      }
      download_button->setText(QObject::tr("Download Fonts"));
      download_button->setEnabled(picked > 0);
      //: Download Fonts window, before the download. %1 is a size such as 2.6 MB, %2 a web host.
      summary->setText(picked > 0 ? QObject::tr("Download size: %1, from %2")
                                        .arg(size_text(bytes), offers.front().family.fonts.front().url.host())
                                  : QString());
      return;
    }
    //: Button of the Download Fonts window: downloads the fonts that failed once more.
    download_button->setText(running && !retrying ? QObject::tr("Download Fonts") : QObject::tr("Try Again"));
    download_button->setEnabled(!running && failed > 0);
    download_button->setVisible(running || failed > 0);
    close_button->setText(running ? QObject::tr("Cancel") : QObject::tr("Close"));
    if (running) {
      //: Download Fonts window, during the download. %1 is how many fonts were added so far, %2 how many are downloaded in all.
      summary->setText(QObject::tr("Fonts added to Patchy: %1 of %2.")
                           .arg(added)
                           .arg(std::ranges::count_if(rows, [](const Row& row) { return row.pick->isChecked(); })));
    } else {
      QStringList lines;
      if (added > 0) {
        //: Download Fonts window, after the download. %1 is a number.
        lines << QObject::tr("Fonts added to Patchy: %1.").arg(added);
      }
      int installed = 0;
      int not_installed = 0;
      for (const auto& download : downloader.downloads()) {
        if (download.state == DownloadState::added) {
          installed += installed_for_all_apps(download.install) ? 1 : 0;
          not_installed += download.install.state == InstallState::failed ? 1 : 0;
        }
      }
      if (installed > 0) {
        //: Download Fonts window, after the download. %1 is how many of the added fonts the user's other programs can use too.
        lines << QObject::tr("Installed for all apps: %1.").arg(installed);
      }
      if (not_installed > 0) {
        //: Download Fonts window, after the download. %1 is how many of the added fonts could not be installed for the user's other programs.
        lines << QObject::tr("Not installed for all apps: %1.").arg(not_installed);
      }
      if (failed > 0) {
        //: Download Fonts window, after the download. %1 is how many fonts could not be downloaded.
        lines << QObject::tr("Not downloaded: %1.").arg(failed);
      }
      summary->setText(lines.join(QLatin1Char(' ')));
      (added > 0 && failed == 0 ? close_button : download_button)->setDefault(true);
    }
  };
  downloader.changed = [&](std::size_t index) {
    if (downloader.downloads()[index].state == DownloadState::downloading) {
      refresh_row(index);  // every chunk that arrives
    } else {
      refresh();
    }
  };
  downloader.finished = [&] {
    refresh();
    // Started by the user's own button before the window: done once everything arrived.
    if (start == OpenFontDownloadStart::at_once && count(DownloadState::added) > 0 &&
        count(DownloadState::failed) + count(DownloadState::cancelled) == 0) {
      dialog.accept();
    }
  };
  for (const auto& row : rows) {
    QObject::connect(row.pick, &QCheckBox::toggled, &dialog, [&refresh](bool) { refresh(); });
  }
  QObject::connect(install_check, &QCheckBox::toggled, &dialog, [intro](bool checked) {
    app_settings().setValue(kInstallForAllAppsKey, checked);
    intro->setText(intro_text(checked));
  });
  QObject::connect(download_button, &QPushButton::clicked, &dialog, [&] {
    if (!started) {
      downloader.set_install_for_all_apps(can_install && install_check->isChecked());
    }
    std::vector<bool> wanted;
    for (const auto& row : rows) {
      wanted.push_back(row.pick->isChecked());
    }
    retrying = started;
    started = true;
    downloader.start(wanted, retrying);
    refresh();
  });
  dialog.stop_running = [&downloader] {
    if (!downloader.running()) {
      return false;
    }
    downloader.cancel();
    return true;
  };
  QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);

  append_themed_style(
      dialog,
      QStringLiteral("QLabel[patchyOpenFontReason=\"true\"] { color: @text_secondary; }"
                     "QFrame#openFontRowDivider { background: @dlg_divider; color: @dlg_divider; min-height: 1px; "
                     "max-height: 1px; border: 0; }"
                     "QPushButton[patchyLicenseTag=\"true\"] { min-width: 0; padding: 1px 7px; }"));
  refresh();
  download_button->setDefault(true);
  rows_widget->ensurePolished();
  const auto hint = rows_widget->sizeHint();
  const auto row_height = std::max(1, hint.height() / std::max<int>(1, static_cast<int>(rows.size())));
  scroll->setMinimumWidth(rows_widget->minimumSizeHint().width() +
                          (rows.size() > kRowsWithoutScrolling ? scroll->verticalScrollBar()->sizeHint().width() : 0));
  scroll->setMinimumHeight(std::min(hint.height(), row_height * kRowsWithoutScrolling) + 4);
  dialog.resize(std::max(620, dialog.sizeHint().width()), dialog.sizeHint().height());
  remember_dialog_position(dialog);
  if (start == OpenFontDownloadStart::at_once) {
    QTimer::singleShot(0, download_button, &QPushButton::click);
  }
  exec_dialog(dialog);
  return count(DownloadState::added);
}

}  // namespace patchy::ui
