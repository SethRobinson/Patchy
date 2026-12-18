#include "ui/find_matching_font_dialog.hpp"

#include "ui/app_settings.hpp"
#include "ui/dialog_utils.hpp"
#include "ui/font_match_line_picker.hpp"
#include "ui/font_match_text_layer.hpp"
#include "ui/model_download_dialog.hpp"
#include "ui/open_font_download.hpp"
#include "ui/open_font_download_dialog.hpp"
#include "ui/open_font_index.hpp"
#include "ui/theme_palette.hpp"
#include "ui/theme_qss.hpp"
#include "ui/ui_text_size.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QEventLoop>
#include <QFormLayout>
#include <QKeyEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QPainter>
#include <QPixmap>
#include <QProgressBar>
#include <QPushButton>
#include <QStyledItemDelegate>
#include <QCoreApplication>
#include <QVBoxLayout>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <functional>
#include <memory>

namespace patchy::ui {

namespace {

// Persisted setting keys (permanent identifiers): whether the comparison reads all layers, and
// whether it also searches the Google Fonts index once that is downloaded.
const QString kAllLayersKey = QStringLiteral("fontMatch/allLayers");
const QString kOpenFontsKey = QStringLiteral("fontMatch/googleFonts");

constexpr int kResultCount = 30;
// A first result further away than this is rarely the font (docs/font-matching.md, "Evaluation").
constexpr double kWeakMatch = 0.09;
constexpr int kInstalledKept = 8;  // results that Google Fonts never push out of the list
constexpr int kPreviewHeight = 40;
// A result row draws the typed line no lower than this. A line too long for that shows its first
// words only (font_match_row_text); the comparison is of the whole line either way.
constexpr int kReadableHeight = 28;

// Enter on a result uses it. A plain list passes the key on, and the dialog's default button would
// search again.
class ResultList final : public QListWidget {
public:
  using QListWidget::QListWidget;
  std::function<void()> on_enter;

protected:
  void keyPressEvent(QKeyEvent* event) override {
    if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) && currentItem() != nullptr && on_enter) {
      event->accept();
      on_enter();
      return;
    }
    QListWidget::keyPressEvent(event);
  }
};

constexpr int kDownloadRole = Qt::UserRole + 1;  // the row's font has to be downloaded first
constexpr int kShownTextRole = kFindMatchingFontShownTextRole;
constexpr int kCutRole = kFindMatchingFontCutRole;

QString ellipsis() { return QString(QChar(0x2026)); }

QString state_tag(bool download) {
  return download
             //: Tag beside a font in Find Matching Font's results: it is not on this computer and can be downloaded.
             ? QObject::tr("Download")
             //: Tag beside a font in Find Matching Font's results: it is on this computer already.
             : QObject::tr("Installed");
}

// The width a result row of `item_width` has for its drawn line.
int result_line_room(int item_width, const QFontMetrics& metrics) {
  const int row_width = item_width - 14;
  const int tag_room =
      std::max(metrics.horizontalAdvance(state_tag(true)), metrics.horizontalAdvance(state_tag(false))) + 18;
  return (row_width - tag_room - 20) * 58 / 100;
}

// A result in three columns: the drawn line, the font's name over its size, and the tag.
class ResultDelegate final : public QStyledItemDelegate {
public:
  using QStyledItemDelegate::QStyledItemDelegate;

  void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override {
    QStyleOptionViewItem item(option);
    initStyleOption(&item, index);
    const auto* style = item.widget != nullptr ? item.widget->style() : QApplication::style();
    style->drawPrimitive(QStyle::PE_PanelItemViewItem, &item, painter, item.widget);
    const bool selected = (item.state & QStyle::State_Selected) != 0;
    const bool download = index.data(kDownloadRole).toBool();
    const QRect row = item.rect.adjusted(6, 3, -8, -3);
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing);
    painter->setRenderHint(QPainter::SmoothPixmapTransform);

    const QFontMetrics metrics(item.font);
    const auto tag = state_tag(download);
    const int tag_room = std::max(metrics.horizontalAdvance(state_tag(true)), metrics.horizontalAdvance(state_tag(false))) + 18;
    const QSize tag_size(metrics.horizontalAdvance(tag) + 18, metrics.height() + 6);
    const QRect tag_box(row.right() - tag_size.width() + 1, row.center().y() - tag_size.height() / 2, tag_size.width(),
                        tag_size.height());
    const double radius = tag_box.height() / 2.0;
    if (download) {
      painter->setPen(Qt::NoPen);
      painter->setBrush(theme().accent_bright);
      painter->drawRoundedRect(tag_box, radius, radius);
      painter->setPen(theme().text_on_accent_bright);
    } else {
      const QColor ink = selected ? theme().list_selection_text : theme().text_secondary;
      painter->setPen(QPen(ink, 1.0));
      painter->setBrush(Qt::NoBrush);
      painter->drawRoundedRect(QRectF(tag_box).adjusted(0.5, 0.5, -0.5, -0.5), radius, radius);
    }
    painter->drawText(tag_box, Qt::AlignCenter, tag);

    const int space = row.width() - tag_room - 20;
    const int line_room = result_line_room(item.rect.width(), metrics);
    const bool cut = index.data(kCutRole).toBool();
    const int dots_room = cut ? metrics.horizontalAdvance(ellipsis()) + 4 : 0;
    const auto picture = item.icon.pixmap(QSize(4096, kPreviewHeight), item.widget != nullptr ? item.widget->devicePixelRatioF() : 1.0);
    if (!picture.isNull()) {
      QSizeF size = picture.deviceIndependentSize();
      size.scale(QSizeF(line_room - dots_room, row.height()), Qt::KeepAspectRatio);
      size = size.boundedTo(picture.deviceIndependentSize());
      const QRectF drawn(row.left(), row.center().y() - size.height() / 2.0, size.width(), size.height());
      painter->drawPixmap(drawn, picture, QRectF(picture.rect()));
      if (cut) {
        // The line goes on: the dots are the dialog's, not the font's, so every row has them.
        painter->setPen(selected ? theme().list_selection_text : theme().text_secondary);
        painter->drawText(QRectF(drawn.right() + 4, drawn.top(), dots_room, drawn.height()),
                          Qt::AlignLeft | Qt::AlignBottom | Qt::TextSingleLine, ellipsis());
      }
    }
    const QRect words(row.left() + line_room + 10, row.top(), space - line_room, row.height());
    const auto lines = index.data(Qt::DisplayRole).toString().split(QLatin1Char('\n'));
    const int height = metrics.lineSpacing();
    const int top = words.center().y() - height;
    painter->setPen(selected ? theme().list_selection_text : theme().text_primary);
    painter->drawText(QRect(words.left(), top, words.width(), height), Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine,
                      metrics.elidedText(lines.value(0), Qt::ElideRight, words.width()));
    painter->setPen(selected ? theme().list_selection_text : theme().text_secondary);
    painter->drawText(QRect(words.left(), top + height, words.width(), height),
                      Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine,
                      metrics.elidedText(lines.value(1), Qt::ElideRight, words.width()));
    painter->restore();
  }

  QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex&) const override {
    return {200, std::max(kPreviewHeight, QFontMetrics(option.font).lineSpacing() * 2) + 10};
  }
};

// The selection as the dialog shows it: at most kPreviewHeight * 2 high, as wide as the list.
QPixmap selection_pixmap(const QImage& image, int max_width) {
  if (image.isNull()) {
    return {};
  }
  QImage shown = image.convertToFormat(QImage::Format_ARGB32);
  const int height = std::min(shown.height(), kPreviewHeight * 2);
  shown = shown.scaledToHeight(std::max(1, height), Qt::SmoothTransformation);
  if (shown.width() > max_width) {
    shown = shown.scaledToWidth(max_width, Qt::SmoothTransformation);
  }
  return QPixmap::fromImage(shown);
}

// A drawn line in `color`, cropped to its ink.
QPixmap ink_pixmap(const std::optional<patchy::FontMatchInk>& ink, const QColor& color) {
  if (!ink.has_value()) {
    return {};
  }
  const auto box = font_match_ink_box(*ink, 0.02f);
  if (!box.has_value()) {
    return {};
  }
  QImage image(box->width(), box->height(), QImage::Format_ARGB32);
  for (int y = 0; y < box->height(); ++y) {
    auto* row = reinterpret_cast<QRgb*>(image.scanLine(y));
    for (int x = 0; x < box->width(); ++x) {
      const int alpha = static_cast<int>(std::lround(ink->at(box->x0 + x, box->y0 + y) * color.alpha()));
      row[x] = qRgba(color.red(), color.green(), color.blue(), alpha);
    }
  }
  image = image.scaledToHeight(kPreviewHeight * 2, Qt::SmoothTransformation);
  image.setDevicePixelRatio(2.0);  // all its detail on a dense screen, scaled down on others
  return QPixmap::fromImage(image);
}

int megabytes(qint64 bytes) { return static_cast<int>((bytes + 500000) / 1000000); }

QString face_name(const FontMatchCandidate& candidate) {
  return candidate.style.isEmpty() ? candidate.family
                                   : QObject::tr("%1 %2", "font family, then style").arg(candidate.family, candidate.style);
}

}  // namespace

bool download_open_font_index(QWidget* parent, QString& error) {
  const auto total = megabytes(open_font_index_bytes());
  const auto heading = [total](qint64 received) {
    return QObject::tr("Downloading the Google Fonts list... %1 of %2 MB").arg(megabytes(received)).arg(total);
  };
  ModelDownloadDialog dialog(parent);
  dialog.setObjectName(QStringLiteral("openFontIndexDownloadDialog"));
  dialog.setWindowTitle(QObject::tr("Google Fonts List"));
  dialog.set_heading(heading(0));
  remember_dialog_position(dialog);
  dialog.show();
  ModelDownloadResult result;
  bool done = false;
  QEventLoop wait_loop;
  const auto job = start_model_download(
      &dialog, open_font_index_folder(), open_font_index_files(),
      [&](const ModelDownloadProgress& progress) {
        dialog.set_heading(heading(progress.received));
        dialog.set_progress(progress);
      },
      [&](ModelDownloadResult finished) {
        result = std::move(finished);
        done = true;
        wait_loop.quit();
      });
  QObject::connect(&dialog, &QDialog::rejected, &dialog, [&job] { job->cancel(); });
  if (!done) {
    wait_loop.exec();
  }
  if (!result.ok && !result.cancelled) {
    error = font_download_failure_text(result.failure);
    if (error.isEmpty()) {
      error = result.error;
    }
  }
  return result.ok && open_font_index_present();
}

std::optional<FindMatchingFontChoice> request_find_matching_font(QWidget* parent,
                                                                 const FindMatchingFontContext& context) {
  QDialog dialog(parent);
  dialog.setObjectName(QStringLiteral("findMatchingFontDialog"));
  dialog.setWindowTitle(QObject::tr("Find Matching Font"));
  auto* layout = new QVBoxLayout(&dialog);

  auto* intro = new QLabel(
      QObject::tr("Type the text the selection shows. Patchy draws it in each installed font and lists the "
                  "closest ones first."),
      &dialog);
  intro->setObjectName(QStringLiteral("findMatchingFontIntroLabel"));
  intro->setWordWrap(true);
  layout->addWidget(intro);

  auto* selection = new QLabel(&dialog);
  selection->setObjectName(QStringLiteral("findMatchingFontSelectionPreview"));
  selection->setAlignment(Qt::AlignCenter);
  selection->setMinimumHeight(kPreviewHeight);
  layout->addWidget(selection);
  // The comparison is of one line. A selection that holds several is narrowed by hand: the user
  // drags a box around one line (font_match_line_picker.hpp), and that box is compared.
  auto* line_row = new QHBoxLayout();
  line_row->addStretch(1);
  auto* pick_line = new QPushButton(QObject::tr("Pick One Line..."), &dialog);
  pick_line->setObjectName(QStringLiteral("findMatchingFontPickLineButton"));
  pick_line->setAutoDefault(false);
  pick_line->setToolTip(
      QObject::tr("For a selection that holds several lines of text: drag a box around the one line to compare"));
  line_row->addWidget(pick_line);
  auto* whole_selection = new QPushButton(QObject::tr("Whole Selection"), &dialog);
  whole_selection->setObjectName(QStringLiteral("findMatchingFontWholeSelectionButton"));
  whole_selection->setAutoDefault(false);
  whole_selection->setToolTip(QObject::tr("Compare everything that is selected again"));
  whole_selection->setVisible(false);
  line_row->addWidget(whole_selection);
  line_row->addStretch(1);
  layout->addLayout(line_row);

  auto* form = new QFormLayout();
  auto* text_row = new QHBoxLayout();
  auto* text = new QLineEdit(&dialog);
  text->setObjectName(QStringLiteral("findMatchingFontTextEdit"));
  text->setPlaceholderText(QObject::tr("The text in the selection"));
  text->setMinimumWidth(ui_text_length(260));
  text_row->addWidget(text, 1);
  auto* read = new QPushButton(QObject::tr("Read Text"), &dialog);
  read->setObjectName(QStringLiteral("findMatchingFontReadTextButton"));
  read->setAutoDefault(false);
  text_row->addWidget(read);
  QPushButton* read_settings = nullptr;
  if (context.read_text_settings) {
    read_settings = new QPushButton(QObject::tr("Read Text Settings..."), &dialog);
    read_settings->setObjectName(QStringLiteral("findMatchingFontReadTextSettingsButton"));
    read_settings->setAutoDefault(false);
    read_settings->setToolTip(
        QObject::tr("Choose the text recognition engine and language Read Text uses, or download PP-OCR"));
    text_row->addWidget(read_settings);
  }
  form->addRow(QObject::tr("Text:"), text_row);
  QCheckBox* all_layers = nullptr;
  if (!context.active_layer.isNull()) {
    all_layers = new QCheckBox(QObject::tr("Compare all layers"), &dialog);
    all_layers->setObjectName(QStringLiteral("findMatchingFontAllLayersCheck"));
    all_layers->setChecked(app_settings().value(kAllLayersKey, true).toBool());
    form->addRow(QString(), all_layers);
  }
  QCheckBox* open_fonts_check = nullptr;
  QPushButton* open_fonts_button = nullptr;
  QLabel* open_fonts_note = nullptr;
  layout->addLayout(form);
  if (context.add_open_font && open_fonts::downloads_supported()) {
    auto* open_row = new QHBoxLayout();
    open_fonts_check = new QCheckBox(QObject::tr("Also search Google Fonts"), &dialog);
    open_fonts_check->setObjectName(QStringLiteral("findMatchingFontGoogleFontsCheck"));
    open_row->addWidget(open_fonts_check);
    open_fonts_button = new QPushButton(&dialog);
    open_fonts_button->setObjectName(QStringLiteral("findMatchingFontGoogleFontsButton"));
    open_fonts_button->setAutoDefault(false);
    open_row->addWidget(open_fonts_button);
    open_row->addStretch(1);
    layout->addLayout(open_row);
    open_fonts_note = new QLabel(&dialog);
    open_fonts_note->setObjectName(QStringLiteral("findMatchingFontGoogleFontsNote"));
    open_fonts_note->setWordWrap(true);
    open_fonts_note->setTextInteractionFlags(Qt::TextBrowserInteraction);
    layout->addWidget(open_fonts_note);
  }

  auto* run_row = new QHBoxLayout();
  auto* find = new QPushButton(QObject::tr("Find Fonts"), &dialog);
  find->setObjectName(QStringLiteral("findMatchingFontFindButton"));
  find->setDefault(true);
  run_row->addWidget(find);
  auto* progress = new QProgressBar(&dialog);
  progress->setObjectName(QStringLiteral("findMatchingFontProgress"));
  progress->setTextVisible(false);
  progress->setVisible(false);
  run_row->addWidget(progress, 1);
  auto* status = new QLabel(&dialog);
  status->setObjectName(QStringLiteral("findMatchingFontStatusLabel"));
  status->setWordWrap(true);
  run_row->addWidget(status, 1);
  layout->addLayout(run_row);

  auto* list = new ResultList(&dialog);
  list->setObjectName(QStringLiteral("findMatchingFontResultList"));
  list->setIconSize(QSize(ui_text_length(420), kPreviewHeight));
  list->setMinimumSize(ui_text_length(560), ui_text_length(320));
  list->setSpacing(1);
  list->setItemDelegate(new ResultDelegate(list));
  list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  layout->addWidget(list, 1);

  // What Create Text Layer will do with the row that is picked: said in full, because it depends
  // on where the text in the field came from.
  auto* layer_note = new QLabel(&dialog);
  layer_note->setObjectName(QStringLiteral("findMatchingFontLayerNote"));
  layer_note->setWordWrap(true);
  layer_note->setVisible(false);
  layout->addWidget(layer_note);

  auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
  auto* create_layer = buttons->addButton(QObject::tr("Create Text Layer"), QDialogButtonBox::ActionRole);
  create_layer->setObjectName(QStringLiteral("findMatchingFontCreateLayerButton"));
  create_layer->setAutoDefault(false);
  create_layer->setEnabled(false);
  create_layer->setToolTip(QObject::tr("Starts a text layer over the selected line in the picked font, size and color"));
  auto* use = buttons->addButton(QObject::tr("Use Font"), QDialogButtonBox::AcceptRole);
  use->setObjectName(QStringLiteral("findMatchingFontUseButton"));
  use->setAutoDefault(false);
  use->setEnabled(false);
  layout->addWidget(buttons);

  // The box the user dragged around one line, in the selection's pixels; empty: all of it.
  QRect line_box;
  const auto selected_image = [&context, all_layers] {
    return all_layers == nullptr || all_layers->isChecked() ? context.all_layers : context.active_layer;
  };
  const auto current_image = [&] {
    const QImage image = selected_image();
    const QRect box = line_box.intersected(image.rect());
    return box.isEmpty() ? image : image.copy(box);
  };
  const auto show_selection = [&] { selection->setPixmap(selection_pixmap(current_image(), ui_text_length(560))); };
  show_selection();

  // The run in flight. The faces draw on this thread inside Find Fonts' click, which turns the
  // event loop between faces (run_font_match's pump): Stop, or closing the dialog, sets
  // `cancel` from there.
  bool running = false;
  // Read Text is on while an engine can run; without one its tooltip says why.
  bool can_read = false;
  const auto show_read_state = [&] {
    const QString problem = context.read_text && context.read_text_problem ? context.read_text_problem() : QString();
    can_read = static_cast<bool>(context.read_text) && problem.isEmpty();
    read->setEnabled(can_read && !running);
    read->setToolTip(can_read ? QObject::tr("Fill in the text with text recognition to help find the font. The text "
                                            "it reads is never put into a layer.")
                              : problem);
  };
  show_read_state();
  std::atomic<bool> cancel{false};
  std::atomic<int> done{0};
  std::atomic<int> total{0};
  std::vector<FontMatchCandidate> found;
  QString found_text;
  std::shared_ptr<const OpenFontIndex> index;  // loaded by the first search that uses it
  // The field holds text that Read Text filled in. Editing that text keeps it so: only a field
  // the user emptied holds the user's own typing again. Create Text Layer never puts such text
  // into a layer (docs/legal-constraints-scanning.md, "Font matching").
  bool field_was_read = false;
  std::optional<FindMatchingFontLayer> layer_request;
  const auto show_layer_state = [&] {
    const int row = list->currentRow();
    const bool picked = row >= 0 && !running;
    create_layer->setEnabled(picked);
    create_layer->setText(picked && list->item(row)->data(kDownloadRole).toBool()
                              ? QObject::tr("Download and Create Text Layer...")
                              : QObject::tr("Create Text Layer"));
    layer_note->setVisible(row >= 0);
    if (row < 0) {
      return;
    }
    if (field_was_read) {
      layer_note->setText(
          QObject::tr("Read Text only helps find the font, so its text is never put into a layer. Create Text Layer "
                      "starts an empty text layer over the selected line in the picked font, size and color, ready "
                      "for you to type the line. To have the layer filled in, clear the Text field and type the "
                      "line yourself. (Some limits to this feature are due to existing patents.)"));
    } else if (text->text().simplified().isEmpty()) {
      layer_note->setText(QObject::tr("Create Text Layer starts an empty text layer over the selected line in the "
                                      "picked font, size and color, ready for you to type."));
    } else {
      layer_note->setText(QObject::tr("Create Text Layer makes a text layer with the text you typed over the "
                                      "selected line, in the picked font, size and color."));
    }
  };

  const auto show_open_fonts_state = [&] {
    if (open_fonts_check == nullptr) {
      return;
    }
    const bool present = open_font_index_present();
    const int size = megabytes(open_font_index_bytes());
    const QSignalBlocker blocker(open_fonts_check);
    open_fonts_check->setVisible(present);  // before the download the button is the whole choice
    open_fonts_check->setEnabled(present && !running);
    open_fonts_check->setChecked(present && app_settings().value(kOpenFontsKey, true).toBool());
    open_fonts_button->setEnabled(!running);
    //: Buttons of Find Matching Font: the list is the one-time download that lets it search fonts that are not installed.
    open_fonts_button->setText(present ? QObject::tr("Delete List") : QObject::tr("Also Search Google Fonts (%1 MB Download)").arg(size));
    set_themed_label_text(
        *open_fonts_note,
        present ? QObject::tr("Searches a list on this computer. Your picture and text are not sent anywhere.").toHtmlEscaped() +
                      QStringLiteral(" <a style=\"color:@link_text\" href=\"%1\">%2</a>")
                          .arg(QString::fromLatin1(open_font_index_license_url().toEncoded()).toHtmlEscaped(),
                               //: A link that opens the licenses of the Google Fonts list.
                               QObject::tr("Licenses").toHtmlEscaped())
                : QObject::tr("Finds fonts you do not have. The list is downloaded once, from %1. Your picture and text "
                              "are not sent anywhere.")
                      .toHtmlEscaped()
                      .arg(model_download_source_link(open_font_index_files())));
  };
  show_open_fonts_state();

  const auto set_running = [&](bool now) {
    running = now;
    find->setText(now ? QObject::tr("Stop") : QObject::tr("Find Fonts"));
    find->setDefault(!now);  // a second Enter must not stop what the first one started
    find->setAutoDefault(!now);
    progress->setVisible(now);
    text->setEnabled(!now);
    read->setEnabled(!now && can_read);
    pick_line->setEnabled(!now);
    whole_selection->setEnabled(!now);
    if (read_settings != nullptr) {
      read_settings->setEnabled(!now);
    }
    if (all_layers != nullptr) {
      all_layers->setEnabled(!now);
    }
    show_open_fonts_state();
    show_layer_state();
  };
  const auto finish = [&](FontMatchOutcome outcome, const QString& note) {
    set_running(false);
    if (outcome.cancelled) {
      status->setText(QObject::tr("Stopped."));
      return;
    }
    if (!outcome.error.isEmpty()) {
      status->setText(outcome.error);
      return;
    }
    found = std::move(outcome.candidates);
    status->setText(index != nullptr || open_fonts_check == nullptr
                        ? QObject::tr("%n fonts compared", nullptr, outcome.faces_tried)
                        : QObject::tr("%n installed fonts compared. Google Fonts were not searched.", nullptr,
                                      outcome.faces_tried));
    const QColor ink = theme().text_primary;
    // A row draws the line no lower than kReadableHeight: a long line shows its first words, with
    // dots after them. Only the picture is cut; the fonts were compared on the whole line.
    const QFontMetrics metrics(list->font());
    // The whole line has the row's full room; a part leaves room for the dots after it.
    const int whole_room = result_line_room(list->viewport()->width() - 2 * list->spacing(), metrics);
    const int part_room = whole_room - metrics.horizontalAdvance(ellipsis()) - 4;
    for (std::size_t row = 0; row < found.size(); ++row) {
      const auto& candidate = found[row];
      std::optional<patchy::FontMatchInk> drawn;
      QString drawn_text;
      bool drew = false;
      const auto draw = [&](const QString& part) {
        if (drew && part == drawn_text) {
          return;
        }
        drew = true;
        drawn_text = part;
        drawn.reset();
        if (!candidate.is_open_font()) {
          drawn = render_font_match_text({candidate.family, candidate.style}, part, kPreviewHeight * 2,
                                         candidate.tracking);
        } else if (index != nullptr) {
          if (auto lines = index->draw({candidate}, part, kPreviewHeight * 2); !lines.empty()) {
            drawn = std::move(lines.front());
          }
        }
      };
      const auto fits = [&](const QString& part) {
        draw(part);
        if (!drawn.has_value()) {
          return false;
        }
        const auto box = font_match_ink_box(*drawn, 0.02f);
        const int room = part == found_text ? whole_room : part_room;
        return box.has_value() && box->width() * kReadableHeight <= room * box->height();
      };
      QString shown = font_match_row_text(found_text, fits);
      draw(shown);  // the search may have ended on another part
      if (!drawn.has_value() && shown != found_text) {
        shown = found_text;  // the part could not be drawn: the whole line, small
        draw(shown);
      }
      auto* item = new QListWidgetItem(list);
      item->setIcon(QIcon(ink_pixmap(drawn, ink)));
      item->setData(kShownTextRole, shown);
      item->setData(kCutRole, shown != found_text);
      QString label = face_name(candidate);
      if (context.points_for_pixels) {
        const int pixels = std::max(1, static_cast<int>(std::lround(candidate.pixel_size)));
        label += QLatin1Char('\n') + QObject::tr("about %1 pt").arg(context.points_for_pixels(pixels), 0, 'f', 1);
      }
      item->setText(label);
      item->setToolTip(candidate.is_open_font()
                           ? QObject::tr("From Google Fonts, not on this computer. Using it downloads it first.")
                           : QString());
      item->setData(Qt::AccessibleTextRole, QString(label).replace(QLatin1Char('\n'), QLatin1String(", ")) +
                                                QLatin1String(", ") + state_tag(candidate.is_open_font()));
      item->setData(kDownloadRole, candidate.is_open_font());
      item->setData(Qt::UserRole, static_cast<int>(row));
    }
    if (list->count() > 0) {
      list->setCurrentRow(-1);  // the rows have their tags now: the first one names the button
      list->setCurrentRow(0);
      use->setEnabled(true);
      list->setFocus();  // arrows and Enter pick from here
    } else {
      status->setText(QObject::tr("No installed font can draw that text."));
    }
    if (!found.empty() && found.front().cost > kWeakMatch) {
      status->setText(status->text() + QLatin1Char('\n') +
                      QObject::tr("No close match: these are only the nearest fonts. Check the text and the selection."));
    }
    if (!note.isEmpty()) {
      status->setText(status->text() + QLatin1Char('\n') + note);
    }
    show_layer_state();
  };
  const auto start = [&] {
    if (running) {
      cancel.store(true);  // Stop
      return;
    }
    const QString typed = text->text().simplified();
    if (typed.isEmpty()) {
      status->setText(QObject::tr("Type the text the selection shows."));
      text->setFocus();
      return;
    }
    FontMatchRequest request;
    request.selection = current_image();
    request.text = typed;
    request.faces = font_match_faces();
    request.max_results = kResultCount;
    request.one_open_style_per_family = true;
    QString note;
    const bool search_open_fonts = open_fonts_check != nullptr && open_fonts_check->isChecked();
    if (!search_open_fonts) {
      index.reset();
    } else if (index == nullptr) {
      index = OpenFontIndex::load();
      if (index == nullptr) {
        note = QObject::tr("The Google Fonts list is damaged. Delete it and download it again.");
      }
    }
    const int installed_faces = static_cast<int>(request.faces.size());
    const int all_faces = installed_faces + (index != nullptr ? index->header().styles : 0);
    cancel.store(false);
    done.store(0);
    total.store(all_faces);
    found.clear();
    found_text = typed;
    list->clear();
    use->setEnabled(false);
    show_layer_state();
    status->clear();
    progress->setRange(0, std::max(1, total.load()));
    progress->setValue(0);
    set_running(true);
    const auto pump = [&] {
      progress->setValue(done.load());
      QCoreApplication::processEvents(QEventLoop::AllEvents);
    };
    auto outcome = run_font_match(request, cancel, [&](int finished, int) { done.store(finished); }, pump);
    if (index != nullptr && !outcome.cancelled && outcome.error.isEmpty()) {
      auto open = index->match(
          request, cancel, [&](int finished, int) { done.store(installed_faces + finished); }, pump);
      if (!open.error.isEmpty()) {
        // The installed fonts' result still stands.
        note = open.error;
        open = {};
        index.reset();
      } else if (open.cancelled) {
        // Stop during the second half keeps the first.
        note = QObject::tr("Stopped. Google Fonts were not searched.");
        open = {};
      } else if (open.faces_tried == 0) {
        note = QObject::tr("Only installed fonts were compared: the Google Fonts list has no pictures of some of "
                           "these characters.");
      }
      outcome = merge_font_matches(std::move(outcome), std::move(open), kResultCount, kInstalledKept);
    }
    if (dialog.isVisible()) {
      finish(std::move(outcome), note);
    }
  };
  QObject::connect(find, &QPushButton::clicked, &dialog, start);
  // Asks the user to drag a box around one line of the selection. True when one was marked: the
  // box is then what the preview shows, Read Text reads and Find Fonts compares.
  const auto pick_one_line = [&] {
    const auto box = request_font_match_line(&dialog, selected_image(), line_box);
    if (!box.has_value()) {
      return false;
    }
    line_box = *box;
    whole_selection->setVisible(true);
    show_selection();
    // The results were for other pixels.
    found.clear();
    list->clear();
    use->setEnabled(false);
    show_layer_state();
    return true;
  };
  // Reads the text of what is compared into the field. A selection that holds several rows is
  // not joined into one line any more (a whole page gave a line no font draws like the page):
  // the user is asked to mark one line, and that line is read. `ask_for_a_line` is off for that
  // second reading, so a box that still holds two rows fills in both and says so.
  const std::function<void(bool)> read_text = [&](bool ask_for_a_line) {
    if (!can_read) {
      return;
    }
    read->setEnabled(false);
    status->setText(QObject::tr("Reading the text..."));
    QString error;
    const QString recognized = context.read_text(current_image(), &error);
    read->setEnabled(!running && can_read);
    const auto rows = recognized.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    const QString line = rows.join(QLatin1Char(' ')).simplified();
    if (line.isEmpty()) {
      status->setText(error.isEmpty() ? QObject::tr("No text was recognized in the selection.") : error);
      return;
    }
    if (rows.size() > 1 && ask_for_a_line) {
      status->setText(QObject::tr("The selection holds several lines of text, and a match needs one. Press Pick "
                                  "One Line and drag a box around a line, or select a single line."));
      if (pick_one_line()) {
        read_text(false);
      }
      return;
    }
    text->setText(line);
    field_was_read = true;
    show_layer_state();
    status->setText(rows.size() > 1
                        ? QObject::tr("The selection holds more than one line of text. One line gives the closest "
                                      "match: check the text, or select a single line.")
                        : QObject::tr("Check the text, then press Find Fonts."));
  };
  QObject::connect(read, &QPushButton::clicked, &dialog, [&] { read_text(true); });
  QObject::connect(pick_line, &QPushButton::clicked, &dialog, [&] {
    if (!running && pick_one_line()) {
      status->setText(can_read ? QObject::tr("Type the text of the line you marked, or press Read Text.")
                               : QObject::tr("Type the text of the line you marked."));
      text->setFocus();
    }
  });
  QObject::connect(whole_selection, &QPushButton::clicked, &dialog, [&] {
    line_box = {};
    whole_selection->setVisible(false);
    show_selection();
    found.clear();
    list->clear();
    use->setEnabled(false);
    show_layer_state();
    status->clear();
  });
  // Typing: a field the user emptied is the user's own again. The line edit's undo history goes
  // with it (setText drops it), so Undo cannot bring the read text back as if it were typed.
  QObject::connect(text, &QLineEdit::textEdited, &dialog, [&](const QString& now) {
    if (field_was_read && now.isEmpty()) {
      field_was_read = false;
      text->setText(QString());
    }
    show_layer_state();
  });
  if (read_settings != nullptr) {
    QObject::connect(read_settings, &QPushButton::clicked, &dialog, [&] {
      const QString now_used = context.read_text_settings(&dialog);
      show_read_state();  // an engine may have been downloaded, or another one picked
      if (!now_used.isEmpty()) {
        status->setText(now_used);
      }
    });
  }
  if (all_layers != nullptr) {
    QObject::connect(all_layers, &QCheckBox::toggled, &dialog, [&](bool checked) {
      app_settings().setValue(kAllLayersKey, checked);
      show_selection();
    });
  }
  if (open_fonts_check != nullptr) {
    QObject::connect(open_fonts_note, &QLabel::linkActivated, &dialog, [status](const QString& link) {
      if (const auto problem = open_font_link_problem(QUrl(link)); !problem.isEmpty()) {
        status->setText(problem);
      }
    });
    QObject::connect(open_fonts_check, &QCheckBox::toggled, &dialog,
                     [](bool checked) { app_settings().setValue(kOpenFontsKey, checked); });
    QObject::connect(open_fonts_button, &QPushButton::clicked, &dialog, [&] {
      QString error;
      if (open_font_index_present()) {
        index.reset();
        if (!delete_open_font_index(&error)) {
          status->setText(QObject::tr("The Google Fonts list could not be deleted."));
        }
      } else if (download_open_font_index(&dialog, error)) {
        app_settings().setValue(kOpenFontsKey, true);
        show_open_fonts_state();
        if (!text->text().simplified().isEmpty()) {
          start();  // the same line again, now with Google Fonts
          return;
        }
        status->setText(QObject::tr("Press Find Fonts to search Google Fonts too."));
      } else {
        status->setText(error);
      }
      show_open_fonts_state();
    });
  }
  QObject::connect(list, &QListWidget::currentRowChanged, &dialog, [&](int row) {
    use->setEnabled(row >= 0 && !running);
    use->setText(row >= 0 && list->item(row)->data(kDownloadRole).toBool() ? QObject::tr("Download and Use Font...")
                                                                          : QObject::tr("Use Font"));
    show_layer_state();
  });
  const auto use_font = [&] {
    const auto* item = list->currentItem();
    if (item == nullptr || running) {
      return;
    }
    // A font that is not installed is offered for download first; declined, the results stay.
    auto& picked = found[static_cast<std::size_t>(item->data(Qt::UserRole).toInt())];
    if (picked.is_open_font()) {
      const auto listed = context.add_open_font(&dialog, picked.family);
      if (listed.isEmpty()) {
        return;
      }
      picked.family = listed;
    }
    dialog.accept();
  };
  // Create Text Layer: the pick as Use Font makes it, plus where a line in that face starts and
  // the lettering's colour. The text goes along only when the user typed it. Only in the picked
  // face: a font that could not be added (the download failed or was closed) makes no layer.
  QObject::connect(create_layer, &QPushButton::clicked, &dialog, [&] {
    const auto* item = list->currentItem();
    if (item == nullptr || running) {
      return;
    }
    auto& picked = found[static_cast<std::size_t>(item->data(Qt::UserRole).toInt())];
    const QImage reference = current_image();
    FontMatchRequest probe;
    probe.selection = reference;
    probe.text = found_text;
    QString problem;
    const auto target = prepare_font_match_target(probe, problem);
    if (!target.has_value()) {
      status->setText(problem);
      return;
    }
    if (picked.is_open_font()) {
      const auto listed = context.add_open_font(&dialog, picked.family);
      if (listed.isEmpty()) {
        return;
      }
      picked.family = listed;
    }
    if (!font_match_family_available(picked.family)) {
      status->setText(font_match_missing_family_message(picked.family));
      return;
    }
    const QRect box = line_box.intersected(selected_image().rect());
    // No marked line (an empty box): the reference is the whole selection, from its corner.
    const QPoint ink_top_left = (box.isEmpty() ? QPoint() : box.topLeft()) + QPoint(target->box.x0, target->box.y0);
    FontMatchTextFace face;
    face.family = picked.family;
    face.style = font_match_face_style(picked.family, picked.style);
    face.pixel_size = std::max(1, static_cast<int>(std::lround(picked.pixel_size)));
    face.tracking = picked.tracking;
    face.anti_alias = context.text_anti_alias;
    face.color = font_match_text_color(reference);
    FindMatchingFontLayer request;
    // The line the rows were compared on, drawn in the face only to measure where it starts.
    // Unmeasured (the text engine drew nothing): the top of the line's ink.
    const auto measured = draw_font_match_text_line(found_text, face);
    request.origin = measured.has_value() ? font_match_text_origin(*measured, ink_top_left) : ink_top_left;
    request.style = face.style;
    request.color = face.color;
    request.tracking = picked.tracking;
    request.text_was_read = field_was_read;
    request.text = field_was_read ? QString() : text->text().simplified();
    layer_request = std::move(request);
    dialog.accept();
  });
  QObject::connect(list, &QListWidget::itemDoubleClicked, &dialog, use_font);
  list->on_enter = use_font;
  QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, use_font);
  QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
  QObject::connect(&dialog, &QDialog::finished, &dialog, [&] { cancel.store(true); });

  // Room for about eight results at first; the list takes any extra height.
  dialog.resize(dialog.sizeHint().expandedTo(QSize(ui_text_length(640), ui_text_length(680))));
  remember_dialog_position(dialog);
  text->setFocus();
  const int result = exec_dialog(dialog);
  const int row = list->currentRow();
  if (result != QDialog::Accepted || row < 0 || row >= static_cast<int>(found.size())) {
    return std::nullopt;
  }
  const auto& picked = found[static_cast<std::size_t>(list->currentItem()->data(Qt::UserRole).toInt())];
  return FindMatchingFontChoice{picked.family, picked.style,
                                std::max(1, static_cast<int>(std::lround(picked.pixel_size))), picked.is_open_font(),
                                std::move(layer_request)};
}

}  // namespace patchy::ui
