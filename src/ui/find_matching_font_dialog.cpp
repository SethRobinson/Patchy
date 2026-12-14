#include "ui/find_matching_font_dialog.hpp"

#include "ui/app_settings.hpp"
#include "ui/dialog_utils.hpp"
#include "ui/theme_palette.hpp"
#include "ui/ui_text_size.hpp"

#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPixmap>
#include <QProgressBar>
#include <QPushButton>
#include <QCoreApplication>
#include <QVBoxLayout>

#include <algorithm>
#include <atomic>
#include <cmath>

namespace patchy::ui {

namespace {

// Persisted setting key (a permanent identifier): whether the comparison reads all layers.
const QString kAllLayersKey = QStringLiteral("fontMatch/allLayers");

constexpr int kResultCount = 30;
constexpr int kPreviewHeight = 40;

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

// The typed text in one candidate face with its best letter spacing, cropped to its ink.
QPixmap candidate_pixmap(const FontMatchCandidate& candidate, const QString& text, const QColor& color) {
  const auto ink = render_font_match_text({candidate.family, candidate.style}, text, kPreviewHeight * 2,
                                          candidate.tracking);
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
  return QPixmap::fromImage(image.scaledToHeight(kPreviewHeight, Qt::SmoothTransformation));
}

QString face_name(const FontMatchCandidate& candidate) {
  return candidate.style.isEmpty() ? candidate.family
                                   : QObject::tr("%1 %2", "font family, then style").arg(candidate.family, candidate.style);
}

}  // namespace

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
  read->setEnabled(static_cast<bool>(context.read_text));
  read->setToolTip(context.read_text ? QObject::tr("Fill in the text with text recognition")
                                     : context.read_text_unavailable);
  text_row->addWidget(read);
  form->addRow(QObject::tr("Text:"), text_row);
  QCheckBox* all_layers = nullptr;
  if (!context.active_layer.isNull()) {
    all_layers = new QCheckBox(QObject::tr("Compare all layers"), &dialog);
    all_layers->setObjectName(QStringLiteral("findMatchingFontAllLayersCheck"));
    all_layers->setChecked(app_settings().value(kAllLayersKey, true).toBool());
    form->addRow(QString(), all_layers);
  }
  layout->addLayout(form);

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

  auto* list = new QListWidget(&dialog);
  list->setObjectName(QStringLiteral("findMatchingFontResultList"));
  list->setIconSize(QSize(ui_text_length(420), kPreviewHeight));
  list->setMinimumSize(ui_text_length(560), ui_text_length(320));
  list->setSpacing(2);
  layout->addWidget(list, 1);

  auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
  auto* use = buttons->addButton(QObject::tr("Use Font"), QDialogButtonBox::AcceptRole);
  use->setObjectName(QStringLiteral("findMatchingFontUseButton"));
  use->setAutoDefault(false);
  use->setEnabled(false);
  layout->addWidget(buttons);

  const auto current_image = [&context, all_layers] {
    return all_layers == nullptr || all_layers->isChecked() ? context.all_layers : context.active_layer;
  };
  const auto show_selection = [&] { selection->setPixmap(selection_pixmap(current_image(), ui_text_length(560))); };
  show_selection();

  // The run in flight. The faces draw on this thread inside Find Fonts' click, which turns the
  // event loop between faces (run_font_match's pump): Stop, or closing the dialog, sets
  // `cancel` from there.
  bool running = false;
  std::atomic<bool> cancel{false};
  std::atomic<int> done{0};
  std::atomic<int> total{0};
  std::vector<FontMatchCandidate> found;
  QString found_text;

  const auto set_running = [&](bool now) {
    running = now;
    find->setText(now ? QObject::tr("Stop") : QObject::tr("Find Fonts"));
    progress->setVisible(now);
    text->setEnabled(!now);
    read->setEnabled(!now && static_cast<bool>(context.read_text));
    if (all_layers != nullptr) {
      all_layers->setEnabled(!now);
    }
  };
  const auto finish = [&](FontMatchOutcome outcome) {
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
    status->setText(QObject::tr("%n fonts compared", nullptr, outcome.faces_tried));
    const QColor ink = theme().text_primary;
    for (std::size_t index = 0; index < found.size(); ++index) {
      const auto& candidate = found[index];
      auto* item = new QListWidgetItem(list);
      item->setIcon(QIcon(candidate_pixmap(candidate, found_text, ink)));
      QString label = face_name(candidate);
      if (context.points_for_pixels) {
        const int pixels = std::max(1, static_cast<int>(std::lround(candidate.pixel_size)));
        label += QLatin1Char('\n') + QObject::tr("about %1 pt").arg(context.points_for_pixels(pixels), 0, 'f', 1);
      }
      item->setText(label);
      item->setData(Qt::UserRole, static_cast<int>(index));
    }
    if (list->count() > 0) {
      list->setCurrentRow(0);
      use->setEnabled(true);
    } else {
      status->setText(QObject::tr("No installed font can draw that text."));
    }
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
    cancel.store(false);
    done.store(0);
    total.store(static_cast<int>(request.faces.size()));
    found.clear();
    found_text = typed;
    list->clear();
    use->setEnabled(false);
    status->clear();
    progress->setRange(0, std::max(1, total.load()));
    progress->setValue(0);
    set_running(true);
    auto outcome = run_font_match(
        request, cancel,
        [&](int finished, int all) {
          done.store(finished);
          total.store(all);
        },
        [&] {
          progress->setValue(done.load());
          QCoreApplication::processEvents(QEventLoop::AllEvents);
        });
    if (dialog.isVisible()) {
      finish(std::move(outcome));
    }
  };
  QObject::connect(find, &QPushButton::clicked, &dialog, start);
  QObject::connect(text, &QLineEdit::returnPressed, &dialog, [&] {
    if (!running) {
      start();
    }
  });
  QObject::connect(read, &QPushButton::clicked, &dialog, [&] {
    if (!context.read_text) {
      return;
    }
    read->setEnabled(false);
    status->setText(QObject::tr("Reading the text..."));
    QString error;
    const QString recognized = context.read_text(current_image(), &error);
    read->setEnabled(!running);
    // One line is compared: the first line the engine read.
    const QString line = recognized.section(QLatin1Char('\n'), 0, 0).simplified();
    if (line.isEmpty()) {
      status->setText(error.isEmpty() ? QObject::tr("No text was recognized in the selection.") : error);
      return;
    }
    text->setText(line);
    status->setText(QObject::tr("Check the text, then press Find Fonts."));
  });
  if (all_layers != nullptr) {
    QObject::connect(all_layers, &QCheckBox::toggled, &dialog, [&](bool checked) {
      app_settings().setValue(kAllLayersKey, checked);
      show_selection();
    });
  }
  QObject::connect(list, &QListWidget::currentRowChanged, &dialog,
                   [&](int row) { use->setEnabled(row >= 0 && !running); });
  QObject::connect(list, &QListWidget::itemDoubleClicked, &dialog, [&] { dialog.accept(); });
  QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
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
                                std::max(1, static_cast<int>(std::lround(picked.pixel_size)))};
}

}  // namespace patchy::ui
