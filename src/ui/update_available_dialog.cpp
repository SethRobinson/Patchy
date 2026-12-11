// The Update Available prompt with its release notes (update_available_dialog.hpp;
// docs/auto-update.md, "Release notes").

#include "ui/update_available_dialog.hpp"

#include "ui/dialog_utils.hpp"
#include "ui/localization.hpp"
#include "ui/theme_palette.hpp"
#include "ui/theme_qss.hpp"
#include "ui/update_checker.hpp"

#include <QCheckBox>
#include <QDesktopServices>
#include <QFontMetricsF>
#include <QLabel>
#include <QLocale>
#include <QPushButton>
#include <QSizeGrip>
#include <QTextBlock>
#include <QTextBlockFormat>
#include <QTextBrowser>
#include <QTextList>
#include <QTextCharFormat>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextFragment>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace patchy::ui {

namespace {

// QTextDocument's Markdown import colors links with the palette's default blue, unreadable
// on the dark themes; repaint them in the theme's link color.
void recolor_note_links(QTextDocument& document) {
  for (QTextBlock block = document.begin(); block != document.end(); block = block.next()) {
    for (auto it = block.begin(); !it.atEnd(); ++it) {
      const QTextFragment fragment = it.fragment();
      if (!fragment.isValid() || !fragment.charFormat().isAnchor()) {
        continue;
      }
      QTextCursor cursor(&document);
      cursor.setPosition(fragment.position());
      cursor.setPosition(fragment.position() + fragment.length(), QTextCursor::KeepAnchor);
      QTextCharFormat format;
      format.setForeground(theme().link_text);
      cursor.mergeCharFormat(format);
    }
  }
}

// Links open in the browser, never inside the box. Relative ones (a docs/ page) resolve
// against the repository on GitHub; anything but http(s) is ignored.
void open_note_link(const QUrl& link) {
  const auto url = link.isRelative() ? QUrl(QString::fromLatin1(kReleaseNotesLinkBaseUrl)).resolved(link) : link;
  if (url.scheme() == QStringLiteral("https") || url.scheme() == QStringLiteral("http")) {
    QDesktopServices::openUrl(url);
  }
}

// Markdown headings get almost no space above them, so the versions ran together; give
// every version heading after the first a gap.
void space_version_headings(QTextDocument& document) {
  bool first = true;
  for (QTextBlock block = document.begin(); block != document.end(); block = block.next()) {
    if (block.blockFormat().headingLevel() == 0) {
      continue;
    }
    if (!first) {
      QTextCursor cursor(block);
      auto format = block.blockFormat();
      format.setTopMargin(std::max(format.topMargin(), 14.0));
      cursor.setBlockFormat(format);
    }
    first = false;
  }
}

// Markdown list items sit flush against each other, so a long list of notes reads as one
// block; give each item about half a line below it. The lines of a wrapped item keep their
// normal spacing, and the gap scales with the box's font.
void space_list_items(QTextDocument& document) {
  const qreal gap = std::round(QFontMetricsF(document.defaultFont()).lineSpacing() * kReleaseNotesListItemGap);
  for (QTextBlock block = document.begin(); block != document.end(); block = block.next()) {
    if (block.textList() == nullptr) {
      continue;
    }
    QTextCursor cursor(block);
    auto format = block.blockFormat();
    format.setBottomMargin(std::max(format.bottomMargin(), gap));
    cursor.setBlockFormat(format);
  }
}

}  // namespace

QVariant ReleaseNotesBrowser::loadResource(int type, const QUrl& name) {
  // Images and style sheets named by the notes are never fetched: a file:// or UNC (\\server) path
  // read from the notes must not reach the disk or a network server (AGENTS.md). Links are not
  // resources; they open in the browser through anchorClicked.
  (void)type;
  (void)name;
  return {};
}

QString release_notes_markdown(const ReleaseNotesResult& result, const QLocale& locale) {
  if (!result.loaded) {
    return {};
  }
  QStringList parts;
  for (const auto& section : result.selection.sections) {
    const auto date = release_notes_date_text(section.date, locale);
    const auto heading = date.isEmpty() ? UpdateAvailableDialog::tr("Version %1").arg(section.version)
                                        : UpdateAvailableDialog::tr("Version %1 - %2").arg(section.version, date);
    parts.push_back(QStringLiteral("### ") + heading);
    parts.push_back(section.markdown);
  }
  if (result.selection.more_versions) {
    parts.push_back(UpdateAvailableDialog::tr("Older versions are in the full release notes."));
  }
  return parts.join(QStringLiteral("\n\n"));
}

UpdateAvailableDialog::UpdateAvailableDialog(const QString& text, const QString& skip_version_text, QWidget* parent)
    : QDialog(parent) {
  setObjectName(QStringLiteral("updateAvailableMessageBox"));
  setWindowTitle(tr("Update Available"));
  setSizeGripEnabled(true);
  mark_dialog_always_centered(*this);

  auto* layout = new QVBoxLayout(this);
  text_label_ = new QLabel(text, this);
  text_label_->setObjectName(QStringLiteral("updateAvailableText"));
  text_label_->setTextFormat(Qt::PlainText);
  text_label_->setWordWrap(true);
  text_label_->setTextInteractionFlags(Qt::TextSelectableByMouse);
  layout->addWidget(text_label_);

  auto* heading = new QLabel(tr("What's New"), this);
  heading->setObjectName(QStringLiteral("updateReleaseNotesHeading"));
  auto heading_font = heading->font();
  heading_font.setBold(true);
  heading->setFont(heading_font);
  layout->addSpacing(6);
  layout->addWidget(heading);

  notes_ = new ReleaseNotesBrowser(this);
  notes_->setObjectName(QStringLiteral("updateReleaseNotesBrowser"));
  notes_->setOpenLinks(false);
  notes_->setOpenExternalLinks(false);
  notes_->setPlainText(tr("Loading release notes..."));
  notes_->document()->setDocumentMargin(10);
  connect(notes_, &QTextBrowser::anchorClicked, this, [](const QUrl& link) { open_note_link(link); });
  layout->addWidget(notes_, 1);

  auto* all_notes = new QLabel(this);
  all_notes->setObjectName(QStringLiteral("updateAllReleaseNotesLink"));
  all_notes->setTextFormat(Qt::RichText);
  all_notes->setTextInteractionFlags(Qt::TextBrowserInteraction);
  all_notes->setOpenExternalLinks(true);
  set_themed_label_text(*all_notes, QStringLiteral("<a style=\"color:@link_text\" href=\"%1\">%2</a>")
                                        .arg(QString::fromLatin1(kAllReleaseNotesUrl), tr("All release notes").toHtmlEscaped()));
  layout->addWidget(all_notes);

  skip_check_ = new QCheckBox(skip_version_text, this);
  skip_check_->setObjectName(QStringLiteral("updateSkipVersionCheck"));
  layout->addWidget(skip_check_);

  buttons_ = new QDialogButtonBox(this);
  buttons_->setObjectName(QStringLiteral("updateAvailableButtons"));
  connect(buttons_, &QDialogButtonBox::clicked, this, [this](QAbstractButton* button) {
    clicked_button_ = button;
    done(buttons_->buttonRole(button) == QDialogButtonBox::RejectRole ? QDialog::Rejected : QDialog::Accepted);
  });
  // QDialog's size grip sits over the bottom-right corner (Windows, Linux; macOS hides it):
  // keep the last button clear of it.
  if (const auto* grip = findChild<QSizeGrip*>(); grip != nullptr && !grip->isHidden()) {
    buttons_->setContentsMargins(0, 0, grip->sizeHint().width(), 0);
  }
  layout->addWidget(buttons_);

  resize(560, 480);
}

QPushButton* UpdateAvailableDialog::addButton(const QString& text, QDialogButtonBox::ButtonRole role) {
  auto* button = buttons_->addButton(text, role);
  button->setAutoDefault(false);
  return button;
}

void UpdateAvailableDialog::setDefaultButton(QPushButton* button) {
  if (default_button_ != nullptr) {
    default_button_->setDefault(false);
  }
  default_button_ = button;
  if (button != nullptr) {
    button->setDefault(true);
    button->setFocus();
  }
}

QPushButton* UpdateAvailableDialog::defaultButton() const {
  return default_button_;
}

QString UpdateAvailableDialog::text() const {
  return text_label_->text();
}

void UpdateAvailableDialog::set_release_notes(const ReleaseNotesResult& result) {
  if (!result.loaded) {
    notes_->setPlainText(tr("Release notes could not be loaded."));
    return;
  }
  // GitHub's dialect without raw HTML: the notes are Markdown text, never markup that could
  // ask the box for a resource (ReleaseNotesBrowser loads none anyway).
  const QLocale ui_locale(LocalizationManager::instance().current_language());
  notes_->document()->setMarkdown(release_notes_markdown(result, ui_locale),
                                  QTextDocument::MarkdownFeatures(QTextDocument::MarkdownDialectGitHub |
                                                                  QTextDocument::MarkdownNoHTML));
  recolor_note_links(*notes_->document());
  space_version_headings(*notes_->document());
  space_list_items(*notes_->document());
  notes_->moveCursor(QTextCursor::Start);
}

}  // namespace patchy::ui
