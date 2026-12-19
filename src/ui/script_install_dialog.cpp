// Install Script from URL / File dialogs (docs/scripting-packages.md). Every text a
// script or package supplies (names, authors, addresses, descriptions, file names) is
// shown as plain text; the author link label escapes what it shows (package_info.hpp).

#include "ui/script_install_dialog.hpp"

#include "ui/dialog_utils.hpp"
#include "ui/script_install_download.hpp"

#include <QCheckBox>
#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFont>
#include <QFrame>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QVBoxLayout>

#include <algorithm>
#include <memory>

namespace patchy::ui {

namespace {

QLabel* plain_label(const QString& text, QWidget* parent, const QString& object_name = QString()) {
  auto* label = new QLabel(parent);
  label->setTextFormat(Qt::PlainText);
  label->setWordWrap(true);
  label->setText(text);
  if (!object_name.isEmpty()) {
    label->setObjectName(object_name);
  }
  return label;
}

[[nodiscard]] QString version_or_none(const QString& version) {
  return version.isEmpty() ? QCoreApplication::translate("ScriptInstallDialog", "(none)") : version;
}

// The question at the top, and the label of the button that answers it.
struct Heading {
  QString text;
  QString button;
};

Heading heading_for(const ScriptInstallPlan& plan, const ScriptInstallTarget& target) {
  const auto& name = plan.display_name;
  if (!target.exists) {
    return {QCoreApplication::translate("ScriptInstallDialog", "Install %1?").arg(name),
            QCoreApplication::translate("ScriptInstallDialog", "Install")};
  }
  const auto replace = QCoreApplication::translate("ScriptInstallDialog", "Replace");
  if (target.wrong_kind) {
    return {QCoreApplication::translate("ScriptInstallDialog",
                                        "Something named %1 is already in your scripts folder. Replace it?")
                .arg(plan.install_name),
            replace};
  }
  switch (target.order) {
    case PackageVersionOrder::Newer:
      return {QCoreApplication::translate("ScriptInstallDialog", "Update %1 from %2 to %3?")
                  .arg(name, target.installed_version, plan.info.version),
              QCoreApplication::translate("ScriptInstallDialog", "Update")};
    case PackageVersionOrder::Same:
      return {QCoreApplication::translate("ScriptInstallDialog", "%1 %2 is already installed. Install it again?")
                  .arg(name, plan.info.version),
              QCoreApplication::translate("ScriptInstallDialog", "Reinstall")};
    case PackageVersionOrder::Older:
      return {QCoreApplication::translate("ScriptInstallDialog",
                                          "You have %1 installed. This is %2, an older version. Replace it anyway?")
                  .arg(target.installed_version, plan.info.version),
              replace};
    case PackageVersionOrder::Unknown:
      break;
  }
  return {QCoreApplication::translate("ScriptInstallDialog",
                                      "%1 is already installed (installed version: %2, this version: %3). Replace it?")
              .arg(name, version_or_none(target.installed_version), version_or_none(plan.info.version)),
          replace};
}

// One block per script: name and version, the author (a link when a home page is set)
// and the description.
QWidget* scripts_block(const ScriptInstallPlan& plan, QWidget* parent) {
  auto* block = new QWidget(parent);
  block->setObjectName(QStringLiteral("installScriptScripts"));
  auto* layout = new QVBoxLayout(block);
  layout->setContentsMargins(0, 0, 0, 0);
  constexpr std::size_t kMaxShown = 20;
  for (std::size_t index = 0; index < plan.scripts.size() && index < kMaxShown; ++index) {
    const auto& script = plan.scripts[index];
    // A raw script, and a package's only script without script.json, show the plan's
    // information; a package lists each script under its own header lines.
    const bool single = plan.scripts.size() == 1;
    const auto version = single ? plan.info.version : script.meta.version;
    const auto author = single ? plan.info.author : script.meta.author;
    const auto homepage = single ? plan.info.homepage : script.meta.homepage;
    const auto description = single && !plan.info.description.isEmpty() ? plan.info.description
                                                                          : script.meta.description;
    auto title = script.display_name;
    if (!version.isEmpty()) {
      title = QCoreApplication::translate("ScriptInstallDialog", "%1, version %2").arg(title, version);
    }
    if (!script.path.isEmpty() && !single) {
      title += QStringLiteral("  (%1)").arg(script.path);
    }
    auto* name_label = plain_label(title, block, QStringLiteral("installScriptName%1").arg(index));
    auto bold = name_label->font();
    bold.setBold(true);
    name_label->setFont(bold);
    layout->addWidget(name_label);
    if (!author.isEmpty()) {
      auto* author_label = new QLabel(block);
      author_label->setObjectName(QStringLiteral("installScriptAuthorLink%1").arg(index));
      author_label->setWordWrap(true);
      set_author_link_label(*author_label, QCoreApplication::translate("ScriptInstallDialog", "by %1"), author,
                            homepage_url(homepage));
      layout->addWidget(author_label);
    }
    if (!description.isEmpty()) {
      layout->addWidget(plain_label(description, block, QStringLiteral("installScriptDescription%1").arg(index)));
    }
  }
  if (plan.scripts.size() > kMaxShown) {
    const int more = static_cast<int>(plan.scripts.size() - kMaxShown);
    const auto text = QCoreApplication::translate("ScriptInstallDialog", "and %n more script(s)", nullptr, more);
    layout->addWidget(plain_label(text, block));
  }
  layout->addStretch(1);
  return block;
}

}  // namespace

std::optional<ScriptInstallDownloadResult> request_script_install_download(QWidget* parent) {
  QDialog dialog(parent);
  dialog.setObjectName(QStringLiteral("installScriptUrlDialog"));
  dialog.setWindowTitle(QCoreApplication::translate("ScriptInstallDialog", "Install Script from URL"));
  auto* layout = new QVBoxLayout(&dialog);
  layout->addWidget(plain_label(QCoreApplication::translate(
                                    "ScriptInstallDialog",
                                    "The https:// address of a script (.js) or a script package (.patchyscript or "
                                    ".zip). A GitHub file page or a gist page works too."),
                                &dialog));
  auto* edit = new QLineEdit(&dialog);
  edit->setObjectName(QStringLiteral("installScriptUrlEdit"));
  edit->setPlaceholderText(QStringLiteral("https://"));
  edit->setMinimumWidth(460);
  layout->addWidget(edit);
  auto* message = plain_label(QString(), &dialog, QStringLiteral("installScriptUrlMessage"));
  message->hide();
  layout->addWidget(message);
  auto* progress = new QProgressBar(&dialog);
  progress->setObjectName(QStringLiteral("installScriptUrlProgress"));
  progress->hide();
  layout->addWidget(progress);
  layout->addWidget(plain_label(QCoreApplication::translate(
                                    "ScriptInstallDialog",
                                    "Nothing is installed or run yet: the next step shows what the download holds."),
                                &dialog));
  auto* buttons = new QDialogButtonBox(&dialog);
  auto* download_button =
      buttons->addButton(QCoreApplication::translate("ScriptInstallDialog", "Download"), QDialogButtonBox::AcceptRole);
  download_button->setObjectName(QStringLiteral("installScriptUrlDownloadButton"));
  download_button->setDefault(true);
  auto* cancel_button = buttons->addButton(QDialogButtonBox::Cancel);
  cancel_button->setObjectName(QStringLiteral("installScriptUrlCancelButton"));
  layout->addWidget(buttons);

  ScriptInstallDownload download;
  std::optional<ScriptInstallDownloadResult> result;
  QString source;
  const auto show_message = [message](const QString& text) {
    message->setText(text);
    message->setVisible(!text.isEmpty());
  };
  QObject::connect(&download, &ScriptInstallDownload::progress, &dialog, [progress](qint64 received, qint64 total) {
    if (total > 0) {
      progress->setRange(0, 1000);
      progress->setValue(static_cast<int>(received * 1000 / total));
    } else {
      progress->setRange(0, 0);  // the server did not say how large: a busy bar
    }
  });
  QObject::connect(&download, &ScriptInstallDownload::finished, &dialog, [&] {
    progress->hide();
    edit->setEnabled(true);
    download_button->setEnabled(true);
    if (download.cancelled()) {
      return;  // the dialog is closing
    }
    if (!download.error().isEmpty()) {
      show_message(download.error());
      return;
    }
    ScriptInstallDownloadResult downloaded;
    downloaded.bytes = download.bytes();
    downloaded.name_hint = QUrl::fromPercentEncoding(download.final_url().path().section(QLatin1Char('/'), -1).toUtf8());
    downloaded.source = source;
    result = std::move(downloaded);
    dialog.accept();
  });
  QObject::connect(download_button, &QPushButton::clicked, &dialog, [&] {
    const auto check = script_install_url(edit->text());
    if (!check.error.isEmpty()) {
      show_message(check.error);
      return;
    }
    show_message({});
    source = check.url.toDisplayString();
    edit->setEnabled(false);
    download_button->setEnabled(false);
    progress->setRange(0, 0);
    progress->show();
    download.start(check.url, PackageArchiveLimits{}.max_package_bytes);
  });
  QObject::connect(cancel_button, &QPushButton::clicked, &dialog, [&] {
    download.cancel();
    dialog.reject();
  });
  // Esc and the title bar's close cancel the download too.
  QObject::connect(&dialog, &QDialog::rejected, &dialog, [&download] { download.cancel(); });
  (void)exec_dialog(dialog);
  download.cancel();
  return result;
}

bool request_script_install_confirmation(QWidget* parent, const ScriptInstallPlan& plan,
                                         const ScriptInstallTarget& target) {
  QDialog dialog(parent);
  dialog.setObjectName(QStringLiteral("installScriptDialog"));
  dialog.setWindowTitle(QCoreApplication::translate("ScriptInstallDialog", "Install Script"));
  dialog.setMinimumWidth(560);
  auto* layout = new QVBoxLayout(&dialog);

  const auto heading = heading_for(plan, target);
  auto* heading_label = plain_label(heading.text, &dialog, QStringLiteral("installScriptHeading"));
  auto heading_font = heading_label->font();
  heading_font.setBold(true);
  heading_label->setFont(heading_font);
  layout->addWidget(heading_label);
  if (target.exists && plan.kind == ScriptInstallKind::Package) {
    layout->addWidget(plain_label(
        QCoreApplication::translate("ScriptInstallDialog", "Everything in the installed folder %1 is replaced.")
            .arg(plan.install_name),
        &dialog, QStringLiteral("installScriptReplaceNote")));
  }
  auto* source_label = plain_label(QCoreApplication::translate("ScriptInstallDialog", "From: %1").arg(plan.source),
                                   &dialog, QStringLiteral("installScriptSource"));
  source_label->setTextInteractionFlags(Qt::TextSelectableByMouse);
  layout->addWidget(source_label);
  if (patchy_older_than(plan.info.min_patchy_version)) {
    layout->addWidget(plain_label(QCoreApplication::translate("ScriptInstallDialog",
                                                              "\"%1\" is made for Patchy %2 or later. This is Patchy "
                                                              "%3, so parts of it may not work as intended.")
                                      .arg(plan.display_name, plan.info.min_patchy_version, running_patchy_version()),
                                  &dialog, QStringLiteral("installScriptNeedsNewerPatchy")));
  }

  auto* scroll = new QScrollArea(&dialog);
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  auto* block = scripts_block(plan, scroll);
  scroll->setWidget(block);
  // As tall as the scripts need, up to 220 pixels; then it scrolls.
  const auto* block_layout = block->layout();
  const int needed = block_layout->hasHeightForWidth() ? block_layout->totalHeightForWidth(530)
                                                       : block->sizeHint().height();
  scroll->setFixedHeight(std::min(needed + 4, 220));
  layout->addWidget(scroll);

  const int file_count = static_cast<int>(plan.files.size());
  const auto files_heading = QCoreApplication::translate("ScriptInstallDialog", "%n file(s), %1 in all:", nullptr, file_count);
  layout->addWidget(plain_label(files_heading.arg(script_install_size_text(plan.total_bytes)), &dialog));
  auto* files = new QPlainTextEdit(&dialog);
  files->setObjectName(QStringLiteral("installScriptFiles"));
  files->setReadOnly(true);
  files->setMaximumHeight(110);
  QStringList lines;
  for (const auto& file : plan.files) {
    lines << QStringLiteral("%1    %2").arg(file.path, script_install_size_text(file.bytes.size()));
  }
  files->setPlainText(lines.join(QLatin1Char('\n')));
  layout->addWidget(files);
  if (!plan.warnings.isEmpty()) {
    layout->addWidget(plain_label(plan.warnings.mid(0, 10).join(QLatin1Char('\n')), &dialog,
                                  QStringLiteral("installScriptWarnings")));
  }

  auto* risks_heading = plain_label(QCoreApplication::translate("ScriptInstallDialog", "Before you install"), &dialog);
  risks_heading->setFont(heading_font);
  layout->addWidget(risks_heading);
  // Each item stands alone for translators; the bullets are added here.
  const QStringList risks{
      QCoreApplication::translate("ScriptInstallDialog", "change or delete the contents of your open documents"),
      QCoreApplication::translate("ScriptInstallDialog",
                                  "read, write and delete any file your user account can, on this computer and in "
                                  "network folders it can reach"),
      QCoreApplication::translate("ScriptInstallDialog",
                                  "start the downloads of Patchy's own AI model files (it has no command for other "
                                  "web addresses)"),
  };
  QStringList risk_lines{QCoreApplication::translate(
      "ScriptInstallDialog", "Once installed, a script runs with your permissions whenever you choose it. It can:")};
  for (const auto& risk : risks) {
    risk_lines << QStringLiteral("\u2022 ") + risk;
  }
  risk_lines << QCoreApplication::translate("ScriptInstallDialog",
                                            "Because it can write files anywhere, a harmful script can do as much "
                                            "damage as any program you run. Patchy has not reviewed this script. "
                                            "Nothing runs during the install.");
  layout->addWidget(plain_label(risk_lines.join(QLatin1Char('\n')), &dialog, QStringLiteral("installScriptRisks")));
  auto* trust = new QCheckBox(
      QCoreApplication::translate("ScriptInstallDialog", "I understand the risks and trust where this script came from"),
      &dialog);
  trust->setObjectName(QStringLiteral("installScriptTrustCheckBox"));
  trust->setChecked(false);  // every dialog asks again: never remembered, never preset
  layout->addWidget(trust);

  auto* buttons = new QDialogButtonBox(&dialog);
  auto* install = buttons->addButton(heading.button, QDialogButtonBox::AcceptRole);
  install->setObjectName(QStringLiteral("installScriptInstallButton"));
  install->setEnabled(false);
  auto* cancel = buttons->addButton(QDialogButtonBox::Cancel);
  cancel->setObjectName(QStringLiteral("installScriptCancelButton"));
  // An older version keeps Cancel as the default even once the box is ticked.
  const bool older = target.exists && !target.wrong_kind && target.order == PackageVersionOrder::Older;
  // Neither takes the default when it gets focus, so the choice below holds.
  install->setAutoDefault(false);
  cancel->setAutoDefault(false);
  if (older) {
    cancel->setDefault(true);
  } else {
    install->setDefault(true);
  }
  QObject::connect(trust, &QCheckBox::toggled, install, &QPushButton::setEnabled);
  QObject::connect(install, &QPushButton::clicked, &dialog, [&dialog, trust] {
    if (trust->isChecked()) {
      dialog.accept();
    }
  });
  QObject::connect(cancel, &QPushButton::clicked, &dialog, &QDialog::reject);
  layout->addWidget(buttons);
  return exec_dialog(dialog) == QDialog::Accepted && trust->isChecked();
}

}  // namespace patchy::ui
