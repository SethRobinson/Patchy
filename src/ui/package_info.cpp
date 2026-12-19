#include "ui/package_info.hpp"

#include "ui/theme_file.hpp"
#include "ui/theme_qss.hpp"

#include <QDesktopServices>
#include <QLabel>
#include <QRegularExpression>
#include <QVersionNumber>

#include <utility>

namespace patchy::ui {

namespace {

// Set on a label once its linkActivated is connected, so a label shown again for another
// script keeps one connection that opens the address stored with it.
constexpr const char* kAuthorLinkConnectedProperty = "patchyAuthorLinkConnected";
constexpr const char* kAuthorLinkUrlProperty = "patchyAuthorLinkUrl";

std::function<void(const QUrl&)>& author_link_opener() {
  static std::function<void(const QUrl&)> opener;
  return opener;
}

}  // namespace

bool is_dotted_version(const QString& text) {
  static const QRegularExpression dotted(QStringLiteral("^\\d{1,4}(\\.\\d{1,4}){0,3}$"));
  return dotted.match(text).hasMatch();
}

bool patchy_older_than(const QString& minimum) {
  if (!is_dotted_version(minimum)) {
    return false;
  }
  return QVersionNumber::fromString(minimum) > QVersionNumber::fromString(running_patchy_version());
}

PackageVersionOrder compare_package_versions(const QString& installed, const QString& incoming) {
  if (!is_dotted_version(installed) || !is_dotted_version(incoming)) {
    return PackageVersionOrder::Unknown;
  }
  const auto order = QVersionNumber::compare(QVersionNumber::fromString(incoming).normalized(),
                                             QVersionNumber::fromString(installed).normalized());
  return order > 0 ? PackageVersionOrder::Newer : order < 0 ? PackageVersionOrder::Older : PackageVersionOrder::Same;
}

QUrl homepage_url(const QString& text) {
  const auto trimmed = text.trimmed();
  if (trimmed.isEmpty() || trimmed.size() > 2048) {
    return {};
  }
  const QUrl url(trimmed, QUrl::StrictMode);
  const auto scheme = url.scheme().toLower();
  if (!url.isValid() || (scheme != QStringLiteral("http") && scheme != QStringLiteral("https")) ||
      url.host().isEmpty() || !url.userInfo().isEmpty()) {
    return {};
  }
  return url;
}

void set_author_link_opener_for_testing(std::function<void(const QUrl&)> opener) {
  author_link_opener() = std::move(opener);
}

void set_author_link_label(QLabel& label, const QString& format, const QString& author, const QUrl& homepage) {
  if (author.isEmpty()) {
    label.clear();
    label.setToolTip({});
    label.setProperty(kAuthorLinkUrlProperty, QUrl());
    label.hide();
    return;
  }
  const bool linked = homepage.isValid();
  label.setTextFormat(Qt::RichText);
  label.setOpenExternalLinks(false);
  label.setTextInteractionFlags(linked ? Qt::TextBrowserInteraction : Qt::NoTextInteraction);
  // Escaped for HTML, and "@" written as an entity so the theme token pass
  // (set_themed_label_text) never reads part of a name or address as a color role.
  const auto escape = [](const QString& text) {
    return text.toHtmlEscaped().replace(QLatin1Char('@'), QStringLiteral("&#64;"));
  };
  const auto name = escape(author);
  const auto shown = linked ? QStringLiteral("<a style=\"color:@link_text\" href=\"%1\">%2</a>")
                                  .arg(escape(homepage.toString(QUrl::FullyEncoded)), name)
                            : name;
  // The link color lives inside the rich text, where QSS cannot reach (theme_qss.hpp).
  set_themed_label_text(label, escape(format).arg(shown));
  label.setToolTip(linked ? homepage.toString() : QString());
  label.setProperty(kAuthorLinkUrlProperty, linked ? homepage : QUrl());
  if (!label.property(kAuthorLinkConnectedProperty).toBool()) {
    label.setProperty(kAuthorLinkConnectedProperty, true);
    // The stored address, never the href text, is what opens.
    QObject::connect(&label, &QLabel::linkActivated, &label, [&label](const QString&) {
      const auto url = label.property(kAuthorLinkUrlProperty).toUrl();
      if (!url.isValid()) {
        return;
      }
      if (const auto& opener = author_link_opener(); opener) {
        opener(url);
        return;
      }
      QDesktopServices::openUrl(url);
    });
  }
  label.show();
}

}  // namespace patchy::ui
