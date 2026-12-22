// Gemini Image Tools (docs/gemini-images.md): request bodies, response parsing, shapes,
// and the dialog end to end against a local stand-in for the API. Nothing here reaches the
// network or the system key store.
#include "core/layer.hpp"
#include "image_tools_test_support.hpp"
#include "test_harness.hpp"
#include "ui/app_settings.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/companion_apps.hpp"
#include "ui/gemini_images.hpp"
#include "ui/main_window.hpp"
#include "ui/openai_images_dialog.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"
#include "ui/ui_text_size.hpp"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSpinBox>
#include <QTabBar>
#include <QTabWidget>
#include <QTimer>
#include <QToolButton>

#include <algorithm>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {
using namespace patchy::test::ui;
using namespace patchy::test::image_tools;
namespace gemini = patchy::ui::gemini;
namespace openai = patchy::ui::openai;
using Dialog = patchy::ui::OpenAiImagesDialog;

QImage filled(QSize size, QColor color) {
  QImage image(size, QImage::Format_RGBA8888);
  image.fill(color);
  return image;
}

// Transparent but for `rect`.
QImage patch(QSize size, QRect rect, QColor color) {
  auto image = filled(size, Qt::transparent);
  for (int y = rect.top(); y <= rect.bottom(); ++y) {
    for (int x = rect.left(); x <= rect.right(); ++x) {
      image.setPixelColor(x, y, color);
    }
  }
  return image;
}

QJsonObject image_item(const QImage& image) {
  return {{"type", "image"}, {"mime_type", "image/png"}, {"data", QString::fromLatin1(png_of(image).toBase64())}};
}

// A reply as the Interactions API sends it: a thought step with a draft picture, then the output.
QByteArray reply_with(const QJsonArray& content, int tokens = 1200) {
  const QJsonArray steps{
      QJsonObject{{"type", "thought"}, {"content", QJsonArray{image_item(filled({4, 4}, Qt::magenta))}}},
      QJsonObject{{"type", "model_output"}, {"content", content}}};
  return QJsonDocument(QJsonObject{{"status", "completed"},
                                   {"steps", steps},
                                   {"usage", QJsonObject{{"total_input_tokens", 80},
                                                         {"total_output_tokens", tokens - 80},
                                                         {"total_tokens", tokens}}}})
      .toJson(QJsonDocument::Compact);
}

QByteArray picture_reply(const std::vector<QImage>& images) {
  QJsonArray content;
  for (const auto& image : images) {
    content.append(image_item(image));
  }
  return reply_with(content);
}

QJsonObject body_of(const FakeApi::Request& request) { return QJsonDocument::fromJson(request.body).object(); }
QJsonArray input_of(const QJsonObject& body) { return body.value(QStringLiteral("input")).toArray(); }
QJsonObject format_of(const QJsonObject& body) { return body.value(QStringLiteral("response_format")).toObject(); }
QJsonObject config_of(const QJsonObject& body) { return body.value(QStringLiteral("generation_config")).toObject(); }

QImage input_image(const QJsonArray& input, int index) {
  return QImage::fromData(QByteArray::fromBase64(input.at(index).toObject().value(QStringLiteral("data")).toString().toLatin1()));
}

QString reference_type(const QJsonArray& input, int index) {
  return input.at(index)
      .toObject()
      .value(QStringLiteral("annotations"))
      .toArray()
      .at(0)
      .toObject()
      .value(QStringLiteral("reference_type"))
      .toString();
}

// The text of the input's text parts.
QString prompt_of(const QJsonObject& body) {
  QString text;
  for (const auto& part : input_of(body)) {
    text += part.toObject().value(QStringLiteral("text")).toString();
  }
  return text;
}

int count_images(const QJsonArray& input) {
  return static_cast<int>(std::count_if(input.begin(), input.end(), [](const auto& part) {
    return part.toObject().value(QStringLiteral("type")).toString() == QLatin1String("image");
  }));
}

void ui_gemini_request_bodies_keep_the_rules() {
  openai::GenerateRequest request;
  request.model = QString::fromLatin1(gemini::kImageModel);
  request.prompt = QStringLiteral("A red fox");
  request.background = QStringLiteral("transparent");
  request.aspect_ratio = QStringLiteral("3:2");
  request.resolution = QStringLiteral("2K");
  request.references = std::vector<QImage>(20, filled({8, 8}, Qt::blue));
  auto body = gemini::generation_request_json(request);
  CHECK(body.value(QStringLiteral("model")).toString() == QStringLiteral("gemini-nano-banana-3"));
  CHECK(body.value(QStringLiteral("store")).toBool(true) == false);  // Google keeps no copy
  CHECK(prompt_of(body) == QStringLiteral("A red fox"));
  CHECK(count_images(input_of(body)) == gemini::kMaxReferenceImages);
  CHECK(format_of(body) == (QJsonObject{{"type", "image"},
                                        {"mime_type", "image/png"},
                                        {"background", "transparent"},
                                        {"aspect_ratio", "3:2"},
                                        {"image_size", "2K"}}));
  CHECK(!body.contains(QStringLiteral("generation_config")));  // Automatic leaves the thinking to the model
  request.quality = QStringLiteral("high");
  request.background = QStringLiteral("auto");
  body = gemini::generation_request_json(request);
  CHECK(config_of(body) == (QJsonObject{{"thinking_level", "high"}}));
  CHECK(!format_of(body).contains(QStringLiteral("background")));

  // A mask: white where the picture may change, black where it stays, and no reference images.
  request.background = QStringLiteral("opaque");
  request.aspect_ratio.clear();
  request.edit_image = filled({16, 8}, Qt::gray);
  request.edit_mask = filled({16, 8}, Qt::black);
  for (int y = 0; y < 8; ++y) {
    for (int x = 0; x < 4; ++x) {
      request.edit_mask.setPixelColor(x, y, Qt::transparent);
    }
  }
  body = gemini::generation_request_json(request);
  auto input = input_of(body);
  CHECK(input.size() == 3 && count_images(input) == 2);
  CHECK(reference_type(input, 0) == QStringLiteral("base_image") && reference_type(input, 1) == QStringLiteral("mask"));
  const auto mask = input_image(input, 1);
  CHECK(mask.size() == QSize(16, 8));
  CHECK(mask.pixelColor(3, 4) == QColor(Qt::white) && mask.pixelColor(4, 4) == QColor(Qt::black));
  CHECK(!format_of(body).contains(QStringLiteral("aspect_ratio")));

  // An outline: the picture, the references, then the outlined copy; no mask.
  request.edit_mask = QImage();
  request.edit_markup = patch({16, 8}, QRect(2, 2, 3, 1), QColor(255, 0, 0));
  request.references = {filled({8, 8}, Qt::blue)};
  input = input_of(gemini::generation_request_json(request));
  CHECK(input.size() == 4 && count_images(input) == 3);
  CHECK(reference_type(input, 0).isEmpty());
  CHECK(input_image(input, 0).pixelColor(3, 2) == QColor(Qt::gray));
  CHECK(input_image(input, 1).pixelColor(0, 0) == QColor(Qt::blue));
  CHECK(input_image(input, 2).pixelColor(3, 2) == QColor(255, 0, 0));
  CHECK(input_image(input, 2).pixelColor(9, 6) == QColor(Qt::gray));
  request.references = std::vector<QImage>(20, filled({8, 8}, Qt::blue));
  CHECK(count_images(input_of(gemini::generation_request_json(request))) == gemini::kMaxReferenceImages);

  // Upscale: the picture alone, and nothing the API refuses with it.
  openai::GenerateRequest upscale;
  upscale.model = request.model;
  upscale.prompt = QStringLiteral("ignored");
  upscale.quality = QStringLiteral("high");
  upscale.aspect_ratio = QStringLiteral("1:1");
  upscale.resolution = QStringLiteral("4K");
  upscale.upscale = true;
  upscale.references = {filled({3000, 20}, Qt::green)};
  body = gemini::generation_request_json(upscale);
  CHECK(input_of(body).size() == 1 && input_image(input_of(body), 0).size() == QSize(3000, 20));
  CHECK(format_of(body) == (QJsonObject{{"type", "image"}, {"mime_type", "image/png"}, {"image_size", "4K"}}));
  CHECK(config_of(body) == (QJsonObject{{"image_config", QJsonObject{{"task", "upscale"}}}}));

  // A split never asks for a background: "transparent" would clear the background layer too.
  openai::GenerateRequest split;
  split.background = QStringLiteral("transparent");
  split.split_layers = true;
  split.references = {filled({8, 8}, Qt::green)};
  CHECK(!format_of(gemini::generation_request_json(split)).contains(QStringLiteral("background")));

  const auto describe = gemini::describe_request_json(filled({3000, 1500}, Qt::green));
  CHECK(describe.value(QStringLiteral("model")).toString() == QStringLiteral("gemini-flash-latest"));
  CHECK(describe.value(QStringLiteral("store")).toBool(true) == false);
  CHECK(prompt_of(describe) == QString::fromLatin1(openai::kDescribeInstructions));
  CHECK(input_image(input_of(describe), 0).size() == QSize(openai::kDescribeMaxEdge, openai::kDescribeMaxEdge / 2));
}

void ui_gemini_replies_errors_and_models_parse() {
  QString error;
  // The draft in the thought step is not a result.
  auto result = gemini::parse_images_response(picture_reply({patch({8, 4}, QRect(0, 0, 4, 4), QColor(255, 0, 0, 128))}), &error);
  CHECK(error.isEmpty() && result.images.size() == 1U && result.encoded.size() == 1U);
  CHECK(!result.images.empty() && result.images.front().size() == QSize(8, 4) &&
        result.images.front().pixelColor(1, 1).alpha() == 128);
  CHECK(result.total_tokens == 1200 && result.input_tokens == 80);
  result = gemini::parse_images_response(reply_with({QJsonObject{{"type", "text"}, {"text", "I cannot draw that."}}}), &error);
  CHECK(result.images.empty() && error.contains(QStringLiteral("I cannot draw that.")));
  (void)gemini::parse_images_response(reply_with({}), &error);
  CHECK(error.contains(QStringLiteral("no picture")));
  (void)gemini::parse_images_response("not json", &error);
  CHECK(error.contains(QStringLiteral("could not read")));
  // A refusal can come back as a failed interaction with HTTP 200.
  (void)gemini::parse_images_response(R"({"status": "failed", "errors": [{"code": "image_safety", "message": "x"}]})", &error);
  CHECK(error.contains(QStringLiteral("safety system")));
  const auto described = gemini::parse_describe_response(
      reply_with({QJsonObject{{"type", "text"}, {"text", " A small room. "}}}), &error);
  CHECK(error.isEmpty() && described.text == QStringLiteral("A small room.") && described.total_tokens == 1200);
  (void)gemini::parse_describe_response(reply_with({}), &error);
  CHECK(error.contains(QStringLiteral("no description")));

  const auto message = [](const char* body, int status) { return gemini::api_error_message(body, status); };
  const auto link = [](const char* body, int status) { return gemini::api_error_help(body, status).url; };
  const char* bad_key = R"({"error": {"code": "authentication", "message": "nope"}})";
  CHECK(message(bad_key, 401).contains(QStringLiteral("did not accept")) && link(bad_key, 401).endsWith(QStringLiteral("/apikeys")));
  // The key check's endpoint answers a wrong key with 400 and Google's older error form.
  const char* old_form = R"({"error": {"code": 400, "status": "INVALID_ARGUMENT", "message": "API key not valid. Please pass a valid API key."}})";
  CHECK(message(old_form, 400).contains(QStringLiteral("did not accept")));
  // The picture endpoint wraps the same answer in a list (seen live, 2026-12-22).
  const QByteArray listed = "[" + QByteArray(old_form) + "]";
  CHECK(message(listed.constData(), 400).contains(QStringLiteral("did not accept")) &&
        link(listed.constData(), 400).endsWith(QStringLiteral("/apikeys")));
  const char* no_credit = R"({"error": {"code": "payment_required", "message": "x"}})";
  CHECK(message(no_credit, 402).contains(QStringLiteral("out of credit")) && link(no_credit, 402).endsWith(QStringLiteral("/billing")));
  const char* no_billing = R"({"error": {"code": "failed_precondition", "message": "Billing is disabled."}})";
  CHECK(message(no_billing, 400).contains(QStringLiteral("no free tier")) && link(no_billing, 400).endsWith(QStringLiteral("/billing")));
  const char* busy = R"({"error": {"code": "rate_limit_exceeded", "message": "x"}})";
  CHECK(message(busy, 429).contains(QStringLiteral("Wait a moment")) && link(busy, 429).isEmpty());
  CHECK(message(R"({"error": {"code": "quota_exceeded", "message": "x"}})", 429).contains(QStringLiteral("daily quota")));
  CHECK(message(R"({"error": {"code": "prohibited_content", "message": "x"}})", 400).contains(QStringLiteral("safety system")));
  CHECK(message(R"({"error": {"code": "model_not_found", "message": "x"}})", 404).contains(QStringLiteral("cannot use")));
  CHECK(message("", 503).contains(QStringLiteral("503")));
  CHECK(message(R"({"error": {"code": "invalid_request", "message": "The mask is empty."}})", 400) == QStringLiteral("The mask is empty."));

  const auto models = gemini::image_model_ids(
      R"({"models": [{"name": "models/gemini-flash-latest"}, {"name": "models/gemini-nano-banana-3"}, {"name": "models/gemini-3-pro-image"}]})",
      &error);
  CHECK(models == QStringList({QStringLiteral("gemini-nano-banana-3"), QStringLiteral("gemini-3-pro-image")}));
}

void ui_gemini_shapes_sheets_and_prompts() {
  CHECK(gemini::nearest_aspect_ratio({1500, 1000}) == QStringLiteral("3:2"));
  CHECK(gemini::nearest_aspect_ratio({1000, 1010}) == QStringLiteral("1:1"));
  CHECK(gemini::nearest_aspect_ratio({100, 5000}) == QStringLiteral("1:8"));
  CHECK(gemini::nearest_aspect_ratio({}).isEmpty());
  CHECK(gemini::resolution_for({1024, 1024}) == QStringLiteral("1K"));
  CHECK(gemini::resolution_for({2048, 1152}) == QStringLiteral("2K"));

  // A Cut Out or a split names the picture's own shape or none: never a nearby one, which would
  // need the picture placed in another frame.
  CHECK(gemini::own_aspect_ratio({3000, 2000}) == QStringLiteral("3:2"));
  CHECK(gemini::own_aspect_ratio({1344, 756}) == QStringLiteral("16:9"));
  CHECK(gemini::own_aspect_ratio({500, 300}).isEmpty());
  CHECK(gemini::own_aspect_ratio({}).isEmpty());

  // Traces of alpha the model leaves in empty areas go; a soft edge stays.
  auto traces = filled({3, 1}, QColor(10, 20, 30, 5));
  traces.setPixelColor(1, 0, QColor(10, 20, 30, 6));
  const auto clean = gemini::without_alpha_traces(traces);
  CHECK(clean.pixelColor(0, 0) == QColor(0, 0, 0, 0) && clean.pixelColor(1, 0).alpha() == 6);

  // Every sheet is a shape the model draws exactly, with square panels.
  for (int frames = openai::kMinGifFrames; frames <= openai::kMaxGifFrames; ++frames) {
    const auto layout = gemini::sheet_layout(frames);
    CHECK(layout.frames() >= frames);
    const auto parts = gemini::sheet_aspect_ratio(layout).split(QLatin1Char(':'));
    CHECK(parts.size() == 2 && parts[0].toInt() * layout.rows == parts[1].toInt() * layout.columns);
  }
  CHECK(gemini::sheet_resolution({2, 2}, 512) == QStringLiteral("1K"));
  CHECK(gemini::sheet_resolution({3, 3}, 512) == QStringLiteral("2K"));
  CHECK(gemini::sheet_resolution({4, 4}, 960) == QStringLiteral("4K"));

  CHECK(gemini::upscale_problem({1000, 800}, QStringLiteral("4K")).isEmpty());
  CHECK(!gemini::upscale_problem({1000, 800}, QStringLiteral("8K")).isEmpty());
  CHECK(gemini::upscale_problem({2048, 2048}, QStringLiteral("8K")).isEmpty());
  CHECK(!gemini::upscale_problem({15, 100}, QStringLiteral("2K")).isEmpty());
  CHECK(!gemini::upscale_problem({900, 100}, QStringLiteral("2K")).isEmpty());
  CHECK(!gemini::upscale_problem({9000, 9000}, QStringLiteral("2K")).isEmpty());

  const auto elements = gemini::split_elements(QStringLiteral(" the gate \n\n  a  cat\n"));
  CHECK(elements == QStringList({QStringLiteral("the gate"), QStringLiteral("a cat")}));
  const auto prompt = gemini::split_layers_prompt(elements);
  CHECK(prompt.contains(QStringLiteral("into 3 separate")) && prompt.contains(QStringLiteral("(3) a cat isolated")));
  CHECK(gemini::split_layers_prompt({}).contains(QStringLiteral("3 to 6 separate")));
  // Shadows leave the background and go with their element, or the elements seem to float.
  CHECK(prompt.contains(QStringLiteral("its shadow removed")) && prompt.contains(QStringLiteral("includes the shadow")));
  CHECK(gemini::split_layers_prompt({}).contains(QStringLiteral("includes the shadow")));
  CHECK(gemini::cut_out_prompt(QStringLiteral("100% of %1")).contains(QStringLiteral("100% of %1")));
}

// The names a remembered key lives under are persisted, and differ from OpenAI's.
void ui_gemini_key_is_kept_apart_from_openai() {
  CHECK(gemini::credential_name() == QStringLiteral("com.rtsoft.patchy.gemini"));
  CHECK(gemini::key_file_path().endsWith(QStringLiteral("/gemini-api-key")));
  const auto note = Dialog::key_storage_note(patchy::ui::ImageToolsProvider::Gemini);
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
  CHECK(note.contains(gemini::credential_name()));
#else
  CHECK(note.contains(QStringLiteral("gemini-api-key")) && note.contains(QStringLiteral("GEMINI_API_KEY")));
#endif
  CHECK(note.contains(QStringLiteral("only to Google")) && !note.contains(QStringLiteral("openai"), Qt::CaseInsensitive));
}

const patchy::Document& active_document(patchy::ui::MainWindow& window) {
  return std::as_const(patchy::ui::MainWindowTestAccess::document(window));
}

// The dialog's own steps, run inside run_non_modal_dialog's loop; they end by closing it.
void run_gemini_dialog_steps(patchy::ui::MainWindow& window, FakeApi& api, const std::shared_ptr<QString>& stored_key) {
  using Access = patchy::ui::MainWindowTestAccess;
  auto* dialog = qobject_cast<Dialog*>(find_top_level_dialog(QStringLiteral("geminiImagesDialog")));
  CHECK(dialog != nullptr);
  if (dialog == nullptr) {
    return;
  }
  const auto close = qScopeGuard([dialog] { dialog->reject(); });
  dialog->client().set_base_url(api.base_url());
  const auto widget = [dialog](const char* name) {
    auto* found = dialog->findChild<QWidget*>(QStringLiteral("geminiImages") + QString::fromLatin1(name));
    if (found == nullptr) {
      throw std::runtime_error(std::string("no widget geminiImages") + name);
    }
    return found;
  };
  const auto combo = [&](const char* name) { return qobject_cast<QComboBox*>(widget(name)); };
  const auto text_box = [&](const char* name) { return qobject_cast<QPlainTextEdit*>(widget(name)); };
  auto* tabs = qobject_cast<QTabWidget*>(widget("ModeTabs"));
  auto* generate = qobject_cast<QPushButton*>(widget("GenerateButton"));
  auto* status = qobject_cast<QLabel*>(widget("StatusLabel"));
  auto* key_edit = qobject_cast<QLineEdit*>(widget("KeyEdit"));
  auto* count_one = qobject_cast<QToolButton*>(widget("Count1"));
  auto* count_two = qobject_cast<QToolButton*>(widget("Count2"));
  CHECK(tabs != nullptr && generate != nullptr && status != nullptr && key_edit != nullptr);
  const auto show_tab = [&](Dialog::Tab tab) {
    tabs->setCurrentIndex(dialog->tab_index(tab));
    QApplication::processEvents();
  };
  // Clicks the action button and waits for its `requests` to be answered.
  const auto run = [&](int requests) {
    const auto before = api.requests.size();
    generate->click();
    const bool finished = wait_until([&] { return !dialog->busy() && api.requests.size() >= before + static_cast<std::size_t>(requests); });
    CHECK(finished && api.requests.size() == before + static_cast<std::size_t>(requests));
    if (!finished || api.requests.size() <= before) {
      throw std::runtime_error("no request: " + status->text().toStdString());
    }
    CHECK(api.requests.back().path == "/v1/interactions" && api.requests.back().method == "POST");
    return body_of(api.requests.back());
  };

  // Its own widget names and tabs; every tab name fits, and no tab makes it taller than the main
  // window's smallest height.
  CHECK(dialog->findChildren<QObject*>(QRegularExpression(QStringLiteral("^openAiImages"))).isEmpty());
  QStringList names;
  for (int index = 0; index < tabs->count(); ++index) {
    names.push_back(tabs->tabText(index));
    tabs->setCurrentIndex(index);
    for (int pass = 0; pass < 4; ++pass) {
      QApplication::processEvents();
    }
    CHECK(dialog->height() < window.minimumSizeHint().height());
    (void)capture_widget_artifact("ui_gemini_images_dialog_tab" + std::to_string(index), *dialog);
  }
  CHECK(names == QStringList({"Create", "Edit", "Remove", "Expand", "Upscale", "Extract", "Animate", "Describe", "Config"}));
  CHECK(tabs->tabBar()->width() >= tabs->tabBar()->sizeHint().width());
  CHECK(!combo("AnimateColorsCombo")->isVisibleTo(dialog));
  CHECK(combo("ModelCombo")->count() == 1 && combo("ModelCombo")->currentData().toString() == QStringLiteral("gemini-nano-banana-3"));

  // No key yet: Config opens and nothing is sent.
  show_tab(Dialog::CreateTab);
  text_box("PromptEdit")->setPlainText(QStringLiteral("a small boat"));
  generate->click();
  CHECK(api.requests.empty() && tabs->currentIndex() == dialog->tab_index(Dialog::ConfigTab));
  CHECK(status->text().contains(QStringLiteral("Gemini API key")));
  key_edit->setText(QStringLiteral("test-gemini-key"));
  qobject_cast<QCheckBox*>(widget("RememberCheck"))->setChecked(true);
  api.replies = {{200, R"({"models": [{"name": "models/gemini-nano-banana-3"}]})"}};
  qobject_cast<QPushButton*>(widget("CheckKeyButton"))->click();
  CHECK(wait_until([&] { return !dialog->busy() && api.requests.size() == 1U; }));
  CHECK(api.requests.front().path.startsWith("/v1/models?"));
  CHECK(api.requests.front().headers.toLower().contains("x-goog-api-key: test-gemini-key"));
  CHECK(!api.requests.front().path.contains("test-gemini-key"));
  CHECK(status->text().contains(QStringLiteral("The key works.")));
  CHECK(*stored_key == QStringLiteral("test-gemini-key"));

  // Create, two variations: two requests at once. The canvas is 4:3, the picture transparent.
  // One fails, the other still lands, and the status says so.
  show_tab(Dialog::CreateTab);
  count_two->click();
  combo("ResolutionCombo")->setCurrentIndex(1);
  const auto boat = picture_reply({patch({64, 48}, QRect(0, 0, 32, 48), QColor(0, 0, 255, 200))});
  api.replies = {{200, boat}, {429, R"({"error": {"code": "rate_limit_exceeded", "message": "x"}})"}};
  auto body = run(2);
  CHECK(format_of(body) == (QJsonObject{{"type", "image"},
                                        {"mime_type", "image/png"},
                                        {"background", "transparent"},
                                        {"aspect_ratio", "4:3"},
                                        {"image_size", "2K"}}));
  CHECK(prompt_of(body) == QStringLiteral("a small boat"));
  CHECK(api.requests.back().headers.contains(gemini::kApiRevision));
  CHECK(active_document(window).layers().size() == 2U);
  const auto* created = find_layer_named(active_document(window), "Gemini: a small boat");
  CHECK(created != nullptr && created->pixels().pixel(10, 10)[3] == 200 && created->pixels().pixel(50, 10)[3] == 0);
  CHECK(status->text().contains(QStringLiteral("Added 1 layer(s)")) && status->text().contains(QStringLiteral("1 variation(s) failed")));
  // Two that arrive are two variations of one layer.
  api.reply_body = boat;
  (void)run(2);
  CHECK(dialog->result_count() == 2 && active_document(window).layers().size() == 3U);
  CHECK(status->text().contains(QStringLiteral("400")));  // 2,400 tokens, the sum of both requests
  // Every request refused: nothing is added, and the line links to the fix.
  api.status = 402;
  api.reply_body = R"({"error": {"code": "payment_required", "message": "x"}})";
  (void)run(2);
  CHECK(active_document(window).layers().size() == 3U);
  CHECK(status->text().contains(QStringLiteral("out of credit")) && status->text().contains(QStringLiteral("aistudio.google.com/billing")));
  api.status = 200;
  Access::undo(window);
  Access::undo(window);
  CHECK(active_document(window).layers().size() == 1U);

  // Edit: the selection goes as a mask, never with references; opaque, and no aspect ratio.
  count_one->click();
  show_tab(Dialog::EditTab);
  auto* canvas = Access::canvas(window);
  patchy::PixelBuffer selection(10, 8, patchy::PixelFormat::gray8());
  std::fill(selection.data().begin(), selection.data().end(), std::uint8_t{255});
  canvas->set_selection_from_coverage(QRect(20, 16, 10, 8), selection);
  api.reply_body = picture_reply({filled({96, 72}, QColor(200, 0, 0))});
  text_box("EditPromptEdit")->setPlainText(QStringLiteral("make it red"));
  body = run(1);
  auto input = input_of(body);
  CHECK(count_images(input) == 2 && reference_type(input, 1) == QStringLiteral("mask"));
  CHECK(input_image(input, 0).size() == input_image(input, 1).size());
  CHECK(prompt_of(body) == QStringLiteral("make it red\n\n") + QString::fromLatin1(gemini::kMaskInstructions));
  CHECK(format_of(body).value(QStringLiteral("background")).toString() == QStringLiteral("opaque"));
  CHECK(!format_of(body).contains(QStringLiteral("aspect_ratio")));
  const auto* edited = find_layer_named(active_document(window), "Gemini Edit: make it red");
  CHECK(edited != nullptr && edited->mask().has_value());
  Access::undo(window);
  // With a reference: no mask, the outlined copy last. An empty prompt says nothing to do then.
  dialog->add_reference_for_testing(filled({12, 12}, Qt::blue), QStringLiteral("Blue"));
  body = run(1);
  input = input_of(body);
  CHECK(count_images(input) == 3 && reference_type(input, 0).isEmpty() && reference_type(input, 1).isEmpty());
  CHECK(input_image(input, 1).pixelColor(0, 0) == QColor(Qt::blue));
  CHECK(input_image(input, 2).size() == input_image(input, 0).size() && input_image(input, 2) != input_image(input, 0));
  CHECK(prompt_of(body).endsWith(QString::fromLatin1(gemini::kMarkedCopyInstructions)));
  Access::undo(window);
  text_box("EditPromptEdit")->clear();
  const auto sent_before = api.requests.size();
  generate->click();
  CHECK(!dialog->busy() && api.requests.size() == sent_before);
  CHECK(status->text().contains(QStringLiteral("reference images")));

  // Remove: the mask and the fixed text; the reference stays behind.
  show_tab(Dialog::RemoveTab);
  body = run(1);
  CHECK(count_images(input_of(body)) == 2 && reference_type(input_of(body), 1) == QStringLiteral("mask"));
  CHECK(prompt_of(body) == QString::fromLatin1(openai::kRemovePrompt));
  CHECK(find_layer_named(active_document(window), "Gemini Remove") != nullptr);
  Access::undo(window);

  // Expand: the frame alone, no mask and never an aspect ratio.
  show_tab(Dialog::ExpandTab);
  qobject_cast<QSpinBox*>(widget("ExpandRight"))->setValue(16);
  api.reply_body = picture_reply({filled({80, 48}, QColor(0, 120, 0))});
  body = run(1);
  CHECK(count_images(input_of(body)) == 1 && reference_type(input_of(body), 0).isEmpty());
  CHECK(!format_of(body).contains(QStringLiteral("aspect_ratio")));
  CHECK(active_document(window).width() == 80 && find_layer_named(active_document(window), "Gemini Expand") != nullptr);
  Access::undo(window);
  CHECK(active_document(window).width() == 64);

  // Cut Out: the whole picture even with a selection, a transparent layer without a mask in the
  // object's place, and the selection left as it was.
  show_tab(Dialog::ExtractTab);
  CHECK(generate->text() == QStringLiteral("Cut Out") && widget("Count1")->isVisible());
  const auto selected = canvas->selected_document_rect();
  text_box("ExtractPromptEdit")->setPlainText(QStringLiteral("the boat"));
  api.reply_body = picture_reply({patch({128, 96}, QRect(40, 40, 20, 20), QColor(255, 0, 0))});
  body = run(1);
  CHECK(count_images(input_of(body)) == 1 && input_image(input_of(body), 0).size() == QSize(64, 48));
  CHECK(prompt_of(body) == gemini::cut_out_prompt(QStringLiteral("the boat")));
  CHECK(format_of(body).value(QStringLiteral("background")).toString() == QStringLiteral("transparent"));
  CHECK(format_of(body).value(QStringLiteral("aspect_ratio")).toString() == QStringLiteral("4:3"));
  const auto* cut_out = find_layer_named(active_document(window), "Gemini Cut Out: the boat");
  CHECK(cut_out != nullptr && !cut_out->mask().has_value() && cut_out->metadata().empty());
  CHECK(cut_out != nullptr && cut_out->pixels().pixel(25, 25)[3] == 255 && cut_out->pixels().pixel(45, 25)[3] == 0);
  CHECK(canvas->selected_document_rect() == selected);
  (void)capture_widget_artifact("ui_gemini_images_dialog_cut_out", *dialog);
  Access::undo(window);

  // Split: a folder with the background at the bottom, each element trimmed and in its place, as
  // one undo step. No variations.
  combo("ExtractModeCombo")->setCurrentIndex(1);
  QApplication::processEvents();
  CHECK(generate->text() == QStringLiteral("Split Into Layers") && !widget("Count1")->isVisible());
  (void)capture_widget_artifact("ui_gemini_images_dialog_split", *dialog);
  text_box("ExtractPromptEdit")->setPlainText(QStringLiteral("the boat\nthe bird"));
  const auto background = filled({64, 48}, QColor(0, 80, 160));
  const auto boat_layer = patch({64, 48}, QRect(20, 20, 10, 10), QColor(255, 0, 0));
  const auto bird_layer = patch({64, 48}, QRect(40, 5, 6, 4), QColor(255, 255, 0));
  api.reply_body = picture_reply({background, boat_layer, bird_layer});
  body = run(1);
  CHECK(prompt_of(body) == gemini::split_layers_prompt({QStringLiteral("the boat"), QStringLiteral("the bird")}));
  CHECK(!format_of(body).contains(QStringLiteral("background")));
  CHECK(config_of(body).value(QStringLiteral("thinking_level")).toString() == QStringLiteral("high"));
  const auto* folder = find_layer_named(active_document(window), "Gemini Layers");
  CHECK(folder != nullptr && folder->kind() == patchy::LayerKind::Group && folder->children().size() == 3U);
  if (folder != nullptr && folder->children().size() == 3U) {
    const auto& parts = folder->children();
    CHECK(parts[0].name() == "Gemini Background" && parts[0].bounds().width == 64);
    CHECK(parts[1].name() == "the boat" && parts[1].bounds().x == 20 && parts[1].bounds().width == 10);
    CHECK(parts[2].name() == "the bird" && parts[2].bounds().y == 5 && parts[2].bounds().height == 4);
    CHECK(parts[1].metadata().empty() && folder->metadata().empty());
  }
  CHECK(status->text().contains(QStringLiteral("Added 3 layer(s)")));
  Access::undo(window);
  CHECK(active_document(window).layers().size() == 1U);
  // Another number of layers than asked for: plain numbers instead of the typed names.
  api.reply_body = picture_reply({background, boat_layer});
  (void)run(1);
  folder = find_layer_named(active_document(window), "Gemini Layers");
  CHECK(folder != nullptr && folder->children().size() == 2U && folder->children()[1].name() == "Gemini Layer 1");
  Access::undo(window);
  // More elements than the model separates: said before anything is sent.
  text_box("ExtractPromptEdit")->setPlainText(QStringLiteral("a\nb\nc\nd\ne\nf"));
  const auto before_too_many = api.requests.size();
  generate->click();
  CHECK(!dialog->busy() && api.requests.size() == before_too_many && status->text().contains(QStringLiteral("at most 5")));

  // Upscale: the picture alone; the result is a new document, this one stays.
  show_tab(Dialog::UpscaleTab);
  const auto sessions = Access::session_count(window);
  const auto source_session = window.openai_target_session_id();
  api.reply_body = picture_reply({filled({256, 192}, QColor(10, 20, 30))});
  body = run(1);
  CHECK(input_of(body).size() == 1 && input_image(input_of(body), 0).size() == QSize(64, 48));
  CHECK(config_of(body).value(QStringLiteral("image_config")).toObject().value(QStringLiteral("task")).toString() == QStringLiteral("upscale"));
  CHECK(Access::session_count(window) == sessions + 1);
  CHECK(active_document(window).width() == 256 && window.openai_target_session_id() != source_session);
  CHECK(status->text().contains(QStringLiteral("256 x 192")));

  // Animate: the frames on one sheet, cut into layers of a new document.
  show_tab(Dialog::AnimateTab);
  text_box("AnimatePromptEdit")->setPlainText(QStringLiteral("the boat rocks"));
  qobject_cast<QSpinBox*>(widget("AnimateFramesSpin"))->setValue(5);
  api.reply_body = picture_reply({filled({96, 64}, QColor(0, 0, 90))});
  body = run(1);
  CHECK(format_of(body).value(QStringLiteral("aspect_ratio")).toString() == QStringLiteral("3:2"));
  CHECK(prompt_of(body).contains(QStringLiteral("3 columns and 2 rows")));
  CHECK(active_document(window).layers().size() == 6U && active_document(window).width() == 512);
  CHECK(status->text().contains(QStringLiteral("Gemini drew 6 frames")));

  // Describe: Google's text model; its answer fills the box and nothing else.
  show_tab(Dialog::DescribeTab);
  api.reply_body = reply_with({QJsonObject{{"type", "text"}, {"text", "Six blue frames."}}});
  body = run(1);
  CHECK(body.value(QStringLiteral("model")).toString() == QStringLiteral("gemini-flash-latest"));
  CHECK(text_box("DescribeText")->toPlainText() == QStringLiteral("Six blue frames."));

  // Settings are its own: OpenAI's stay untouched.
  auto settings = patchy::ui::app_settings();
  CHECK(settings.value(QStringLiteral("geminiImages/resolution")).toString() == QStringLiteral("2K"));
  CHECK(settings.value(QStringLiteral("geminiImages/upscaleResolution")).toString() == QStringLiteral("2K"));
  CHECK(!settings.contains(QStringLiteral("openAiImages/resolution")));

  // Stop drops an answer still on its way.
  show_tab(Dialog::DescribeTab);
  text_box("DescribeText")->clear();
  generate->click();
  CHECK(dialog->busy());
  qobject_cast<QPushButton*>(widget("StopButton"))->click();
  CHECK(!dialog->busy() && status->text().contains(QStringLiteral("Google may still bill")));
  QApplication::processEvents(QEventLoop::AllEvents, 50);
  CHECK(text_box("DescribeText")->toPlainText().isEmpty());
}

// The whole path from the menu: every tab's request and what its answer does to the document.
void ui_gemini_images_dialog_runs_every_tab() {
  // A key in the developer's environment would fill the empty key field.
  const EnvironmentVariableRestorer restore_key("GEMINI_API_KEY");
  qunsetenv("GEMINI_API_KEY");
  SettingsGroupRestorer settings_restore(QStringLiteral("geminiImages"));
  SettingsGroupRestorer openai_restore(QStringLiteral("openAiImages"));
  patchy::ui::set_ui_text_size_percent(115);
  const auto restore_text_size = qScopeGuard([] { patchy::ui::set_ui_text_size_percent(100); });
  auto stored_key = std::make_shared<QString>();
  gemini::set_key_store_factory_for_testing([stored_key] { return std::make_unique<MemoryKeyStore>(stored_key); });
  const auto restore_store = qScopeGuard([] { gemini::set_key_store_factory_for_testing(nullptr); });
  FakeApi api;
  CHECK(api.start());

  patchy::ui::MainWindow window;
  show_window(window);
  patchy::Document document(64, 48, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Base", solid_pixels(64, 48, patchy::PixelFormat::rgba8(), QColor(255, 255, 255, 255)));
  window.add_document_session(std::move(document), QStringLiteral("Gemini"));

  auto* action = window.findChild<QAction*>(QStringLiteral("pluginsGeminiImagesAction"));
  auto* companions = window.findChild<patchy::ui::CompanionMenu*>();
  CHECK(action != nullptr && companions != nullptr);
  if (action == nullptr || companions == nullptr) {
    return;
  }
  // Second in Plugins > Companions, under OpenAI's, before the separator.
  emit companions->menu()->aboutToShow();
  const auto entries = companions->menu()->actions();
  CHECK(entries.size() > 2 && entries[0]->objectName() == QStringLiteral("pluginsOpenAiImagesAction") &&
        entries[1] == action && entries[2]->isSeparator());
  bool steps_ran = false;
  QTimer::singleShot(0, guarded([&] {
    run_gemini_dialog_steps(window, api, stored_key);
    steps_ran = true;
  }));
  action->trigger();
  CHECK(steps_ran);
}

}  // namespace

std::vector<patchy::test::TestCase> gemini_images_tests() {
  return {
      {"ui_gemini_request_bodies_keep_the_rules", ui_gemini_request_bodies_keep_the_rules},
      {"ui_gemini_replies_errors_and_models_parse", ui_gemini_replies_errors_and_models_parse},
      {"ui_gemini_shapes_sheets_and_prompts", ui_gemini_shapes_sheets_and_prompts},
      {"ui_gemini_key_is_kept_apart_from_openai", ui_gemini_key_is_kept_apart_from_openai},
      {"ui_gemini_images_dialog_runs_every_tab", ui_gemini_images_dialog_runs_every_tab},
  };
}
