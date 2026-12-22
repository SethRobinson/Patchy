#include "ui/gemini_images.hpp"

#include <QBuffer>
#include <QCoreApplication>
#include <QImageWriter>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcessEnvironment>
#include <QStandardPaths>
#include <QThread>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <limits>
#include <utility>

namespace patchy::ui::gemini {
namespace {

// Messages here are shown in the dialog, so they use its translation context, spelled as a
// literal at each call so lupdate extracts them (docs/localization.md).

// Google asks for at least 300 s; splits and 8K pictures take minutes.
constexpr int kTransferTimeoutMs = 10 * 60 * 1000;
// A request holds at most 100 MB, base64 included. An opaque picture whose PNG is larger than
// this goes as a JPEG instead (only Upscale sends pictures that large).
constexpr qsizetype kMaxPngBytes = 60 * 1000 * 1000;

struct AspectRatio {
  int width;
  int height;
};
// What Nano Banana 3 draws.
constexpr AspectRatio kAspectRatios[] = {{1, 1}, {1, 4}, {1, 8}, {2, 3}, {3, 2}, {3, 4},  {4, 1},
                                         {4, 3}, {4, 5}, {5, 4}, {8, 1}, {9, 16}, {16, 9}, {21, 9}};

std::function<std::unique_ptr<openai::KeyStore>()>& key_store_factory() {
  static std::function<std::unique_ptr<openai::KeyStore>()> factory;
  return factory;
}

QJsonObject text_part(const QString& text) {
  return {{QStringLiteral("type"), QStringLiteral("text")}, {QStringLiteral("text"), text}};
}

QJsonObject encoded_part(const QByteArray& bytes, const char* mime_type, const char* reference_type = nullptr) {
  QJsonObject part{{QStringLiteral("type"), QStringLiteral("image")},
                   {QStringLiteral("mime_type"), QString::fromLatin1(mime_type)},
                   {QStringLiteral("data"), QString::fromLatin1(bytes.toBase64())}};
  if (reference_type != nullptr) {
    part.insert(QStringLiteral("annotations"),
                QJsonArray{QJsonObject{{QStringLiteral("type"), QStringLiteral("image_metadata")},
                                       {QStringLiteral("reference_type"), QString::fromLatin1(reference_type)}}});
  }
  return part;
}

QJsonObject image_part(const QImage& image, const char* reference_type = nullptr) {
  return encoded_part(openai::png_bytes(image), "image/png", reference_type);
}

bool is_opaque(const QImage& image) {
  if (!image.hasAlphaChannel()) {
    return true;
  }
  const auto rgba = image.convertToFormat(QImage::Format_RGBA8888);
  for (int y = 0; y < rgba.height(); ++y) {
    const auto* row = rgba.constScanLine(y);
    for (int x = 0; x < rgba.width(); ++x) {
      if (row[x * 4 + 3] != 255) {
        return false;
      }
    }
  }
  return true;
}

// The picture to upscale, at its own size.
QJsonObject upscale_part(const QImage& image) {
  const auto png = openai::png_bytes(image);
  if (png.size() > kMaxPngBytes && is_opaque(image)) {
    QByteArray jpeg;
    QBuffer buffer(&jpeg);
    buffer.open(QIODevice::WriteOnly);
    QImageWriter writer(&buffer, "jpg");
    writer.setQuality(95);
    if (writer.write(image.convertToFormat(QImage::Format_RGB888))) {
      return encoded_part(jpeg, "image/jpeg");
    }
  }
  return encoded_part(png, "image/png");
}

// Image 1 with the red outline of openai::markup_overlay drawn on it.
QImage marked_copy(const QImage& image, const QImage& markup) {
  auto marked = image.convertToFormat(QImage::Format_RGBA8888);
  const auto overlay = markup.convertToFormat(QImage::Format_RGBA8888);
  for (int y = 0; y < std::min(marked.height(), overlay.height()); ++y) {
    const auto* from = overlay.constScanLine(y);
    auto* to = marked.scanLine(y);
    for (int x = 0; x < std::min(marked.width(), overlay.width()); ++x) {
      if (from[x * 4 + 3] != 0) {
        std::copy_n(from + x * 4, 4, to + x * 4);
      }
    }
  }
  return marked;
}

struct ApiError {
  QString message;
  QString code;  // Google's snake_case code, lower case
};

ApiError error_from(const QJsonObject& error) {
  const auto code = error.value(QStringLiteral("code"));
  // The Interactions API sends the code as text, older endpoints as a number beside `status`;
  // errors[] entries spell it as a URI.
  auto name = code.isString() ? code.toString() : error.value(QStringLiteral("status")).toString();
  name = name.section(QLatin1Char('/'), -1).section(QLatin1Char('#'), -1).toLower();
  return {error.value(QStringLiteral("message")).toString().trimmed(), name};
}

ApiError parse_api_error(const QByteArray& body) {
  const auto document = QJsonDocument::fromJson(body);
  // A wrong key's error arrives inside a list.
  const auto root = document.isArray() ? document.array().first().toObject() : document.object();
  if (const auto error = root.value(QStringLiteral("error")).toObject(); !error.isEmpty()) {
    return error_from(error);
  }
  return error_from(root.value(QStringLiteral("errors")).toArray().first().toObject());
}

bool bad_key(const ApiError& error, int http_status) {
  return http_status == 401 || error.code == QLatin1String("authentication") ||
         error.code == QLatin1String("unauthenticated") ||
         error.message.contains(QStringLiteral("API key not valid"), Qt::CaseInsensitive) ||
         error.message.contains(QStringLiteral("API key expired"), Qt::CaseInsensitive);
}

bool out_of_credit(const ApiError& error, int http_status) {
  return http_status == 402 || error.code == QLatin1String("payment_required");
}

// The key's project has no billing: refused outright, or a free-tier quota of zero.
bool needs_billing(const ApiError& error, int http_status) {
  return (error.code == QLatin1String("failed_precondition") &&
          error.message.contains(QStringLiteral("billing"), Qt::CaseInsensitive)) ||
         (http_status == 429 && error.message.contains(QStringLiteral("limit: 0")));
}

bool blocked(const ApiError& error) {
  static const QStringList kCodes{
      QStringLiteral("safety"),        QStringLiteral("recitation"),
      QStringLiteral("language"),      QStringLiteral("prohibited_content"),
      QStringLiteral("spii"),          QStringLiteral("blocklist"),
      QStringLiteral("image_safety"),  QStringLiteral("image_prohibited_content"),
      QStringLiteral("image_recitation"), QStringLiteral("image_other"),
      QStringLiteral("content_blocked")};
  return kCodes.contains(error.code);
}

QString error_line(const ApiError& error, int http_status) {
  if (bad_key(error, http_status)) {
    return QCoreApplication::translate("patchy::ui::OpenAiImagesDialog", "Google did not accept this API key. Check that it was copied whole, or create a new one.");
  }
  if (out_of_credit(error, http_status)) {
    return QCoreApplication::translate("patchy::ui::OpenAiImagesDialog", "Your Gemini API account is out of credit, so nothing was generated. Add credit to keep going.");
  }
  if (needs_billing(error, http_status)) {
    return QCoreApplication::translate("patchy::ui::OpenAiImagesDialog", "Nano Banana 3 has no free tier. Turn on billing for this key's Google project, then try again.");
  }
  if (error.code == QLatin1String("quota_exceeded")) {
    return QCoreApplication::translate("patchy::ui::OpenAiImagesDialog", "This API key has used up its daily quota. Wait until it resets, or ask Google to raise it.");
  }
  if (http_status == 429) {
    return QCoreApplication::translate("patchy::ui::OpenAiImagesDialog", "Google is limiting requests from this key right now. Wait a moment and try again.");
  }
  if (blocked(error)) {
    return QCoreApplication::translate("patchy::ui::OpenAiImagesDialog", "Google's safety system declined this request. Try rewording the prompt or using other images.");
  }
  if (error.code == QLatin1String("no_image")) {
    return QCoreApplication::translate("patchy::ui::OpenAiImagesDialog", "Gemini's reply held no picture. Try rewording the prompt.");
  }
  if (http_status == 404 || error.code == QLatin1String("model_not_found")) {
    return QCoreApplication::translate("patchy::ui::OpenAiImagesDialog", "This API key cannot use this Gemini model.");
  }
  if (http_status >= 500) {
    return QCoreApplication::translate("patchy::ui::OpenAiImagesDialog", "Google had a problem on its side (HTTP %1). Try again in a moment.").arg(http_status);
  }
  if (!error.message.isEmpty()) {
    return error.message;
  }
  return QCoreApplication::translate("patchy::ui::OpenAiImagesDialog", "Google returned HTTP status %1.").arg(http_status);
}

// The content parts of a reply's model_output steps. A failed reply that still came with HTTP
// 200 sets *error.
QJsonArray output_parts(const QByteArray& body, QJsonObject* root, QString* error) {
  const auto document = QJsonDocument::fromJson(body);
  if (!document.isObject()) {
    *error = QCoreApplication::translate("patchy::ui::OpenAiImagesDialog", "Gemini sent a reply Patchy could not read.");
    return {};
  }
  *root = document.object();
  QJsonArray parts;
  for (const auto& entry : root->value(QStringLiteral("steps")).toArray()) {
    const auto step = entry.toObject();
    if (step.value(QStringLiteral("type")).toString() != QLatin1String("model_output")) {
      continue;  // thought steps hold drafts of the picture
    }
    for (const auto& part : step.value(QStringLiteral("content")).toArray()) {
      parts.append(part);
    }
  }
  const auto failure = parse_api_error(body);
  if (parts.isEmpty() && (!failure.code.isEmpty() || !failure.message.isEmpty())) {
    *error = error_line(failure, 200);
  }
  return parts;
}

QString output_text(const QJsonArray& parts) {
  QStringList texts;
  for (const auto& entry : parts) {
    const auto part = entry.toObject();
    if (part.value(QStringLiteral("type")).toString() == QLatin1String("text")) {
      if (const auto text = part.value(QStringLiteral("text")).toString().trimmed(); !text.isEmpty()) {
        texts.push_back(text);
      }
    }
  }
  return texts.join(QStringLiteral("\n\n"));
}

}  // namespace

QUrl default_base_url() { return QUrl(QStringLiteral("https://generativelanguage.googleapis.com/v1beta")); }

QString resolution_for(QSize pixels) {
  constexpr double kOneK = 1024.0 * 1024.0;
  return static_cast<double>(pixels.width()) * pixels.height() <= 1.2 * kOneK ? QStringLiteral("1K") : QStringLiteral("2K");
}

QString nearest_aspect_ratio(QSize size) {
  if (size.isEmpty()) {
    return {};
  }
  const double wanted = std::log(static_cast<double>(size.width()) / size.height());
  const auto distance = [wanted](const AspectRatio& ratio) {
    return std::abs(std::log(static_cast<double>(ratio.width) / ratio.height) - wanted);
  };
  const auto* best = std::min_element(std::begin(kAspectRatios), std::end(kAspectRatios),
                                      [&](const auto& a, const auto& b) { return distance(a) < distance(b); });
  return QStringLiteral("%1:%2").arg(best->width).arg(best->height);
}

QString own_aspect_ratio(QSize size) {
  const auto ratio = nearest_aspect_ratio(size);
  if (ratio.isEmpty()) {
    return {};
  }
  const double drawn = ratio.section(QLatin1Char(':'), 0, 0).toDouble() / ratio.section(QLatin1Char(':'), 1, 1).toDouble();
  // Google's own sizes miss their ratio by up to 2% (1344x756, 895x1120).
  const double shape = static_cast<double>(size.width()) / size.height();
  return std::abs(std::log(shape / drawn)) <= 0.02 ? ratio : QString();
}

QString cut_out_prompt(const QString& wanted) {
  return QStringLiteral(
             "Segment and extract only the following from this image onto a transparent background: %1\n\n"
             "Keep it at its original canvas position, scale, lighting and edge detail; do not re-center, enlarge, "
             "crop or redraw it. Remove everything else, including the background and any shadow that falls on it.")
      .arg(wanted);
}

QStringList split_elements(const QString& text) {
  QStringList elements;
  for (const auto& line : text.split(QLatin1Char('\n'))) {
    if (const auto element = line.simplified(); !element.isEmpty()) {
      elements.push_back(element);
    }
  }
  return elements;
}

QString split_layers_prompt(const QStringList& elements) {
  // Without this the shadows are in no layer and the elements seem to float.
  const auto shadows = QStringLiteral(
      " Each element's layer includes the shadow that element casts, as soft semi-transparent black, so that the layers "
      "stacked in order look like the original image.");
  auto text = elements.isEmpty()
                  ? QStringLiteral("Decompose this image into 3 to 6 separate full-canvas registered layers")
                  : QStringLiteral("Decompose this image into %1 separate full-canvas registered layers")
                        .arg(elements.size() + 1);
  text += QStringLiteral(
      ", keeping every element at its EXACT original pixel coordinates and scale (do not re-center, enlarge, or crop "
      "any layer), in this order from back to front: (1) the clean, fully inpainted background with ");
  if (elements.isEmpty()) {
    return text + QStringLiteral(
                      "all foreground subjects and their shadows removed, then (2) and onward each main foreground "
                      "element on its own layer, isolated at its exact original position and size on a transparent "
                      "background.") +
           shadows;
  }
  text += QStringLiteral("every element listed below and its shadow removed");
  for (qsizetype index = 0; index < elements.size(); ++index) {
    text += QStringLiteral(", (%1) ").arg(index + 2) + elements[index] +
            QStringLiteral(" isolated at its exact original position and size on a transparent background");
  }
  return text + QLatin1Char('.') + shadows;
}

openai::SheetLayout sheet_layout(int frames) {
  if (frames <= 4) {
    return {2, 2};
  }
  if (frames <= 6) {
    return {3, 2};
  }
  if (frames <= 9) {
    return {3, 3};
  }
  return frames <= 12 ? openai::SheetLayout{4, 3} : openai::SheetLayout{4, 4};
}

QString sheet_aspect_ratio(openai::SheetLayout layout) { return nearest_aspect_ratio({layout.columns, layout.rows}); }

QString sheet_resolution(openai::SheetLayout layout, int edge) {
  // The sheet's area at 1K is about 1024x1024; each tier doubles its sides.
  const double panel = 1024.0 / std::sqrt(static_cast<double>(layout.columns) * layout.rows);
  return edge <= panel ? QStringLiteral("1K") : edge <= 2.0 * panel ? QStringLiteral("2K") : QStringLiteral("4K");
}

QString upscale_problem(QSize size, const QString& resolution) {
  const auto shorter = std::min(size.width(), size.height());
  const auto longer = std::max(size.width(), size.height());
  if (shorter < 16 || longer > 16384 || longer > 8 * shorter ||
      static_cast<std::int64_t>(size.width()) * size.height() > 8192LL * 8192LL) {
    return QCoreApplication::translate("patchy::ui::OpenAiImagesDialog", "Upscale takes pictures from 16 to 16384 px on a side, up to 67 megapixels, with one side at most 8 times the other.");
  }
  const auto patches = static_cast<std::int64_t>((size.width() + 31) / 32) * ((size.height() + 31) / 32);
  if (resolution == QLatin1String("8K") && patches <= 2048 && longer < 4096) {
    return QCoreApplication::translate("patchy::ui::OpenAiImagesDialog", "This picture is too small to upscale to 8K at once. Upscale it to 2K first, then upscale the result.");
  }
  return {};
}

QImage hard_mask(const QImage& mask) {
  const auto source = mask.convertToFormat(QImage::Format_RGBA8888);
  QImage plane(source.size(), QImage::Format_Grayscale8);
  for (int y = 0; y < source.height(); ++y) {
    const auto* from = source.constScanLine(y);
    auto* to = plane.scanLine(y);
    for (int x = 0; x < source.width(); ++x) {
      to[x] = from[x * 4 + 3] == 0 ? 255 : 0;
    }
  }
  return plane;
}

QImage without_alpha_traces(const QImage& image) {
  auto clean = image.convertToFormat(QImage::Format_RGBA8888);
  for (int y = 0; y < clean.height(); ++y) {
    auto* row = clean.scanLine(y);
    for (int x = 0; x < clean.width(); ++x) {
      if (row[x * 4 + 3] <= 5) {
        std::fill_n(row + x * 4, 4, std::uint8_t{0});
      }
    }
  }
  return clean;
}

QJsonObject generation_request_json(const openai::GenerateRequest& request) {
  QJsonArray input;
  if (request.upscale) {
    // The picture alone: Google refuses a prompt or an aspect ratio with it.
    if (!request.references.empty()) {
      input.append(upscale_part(request.references.front()));
    }
  } else {
    const bool masked = !request.edit_image.isNull() && !request.edit_mask.isNull();
    const bool marked = !masked && !request.edit_image.isNull() && !request.edit_markup.isNull();
    if (!request.edit_image.isNull()) {
      input.append(image_part(request.edit_image, masked ? "base_image" : nullptr));
    }
    if (masked) {
      QByteArray mask;
      QBuffer buffer(&mask);
      buffer.open(QIODevice::WriteOnly);
      (void)hard_mask(request.edit_mask).save(&buffer, "PNG");
      input.append(encoded_part(mask, "image/png", "mask"));
    } else {
      // Reference images never go with a mask (docs/legal-constraints.md, "Prompt-driven image
      // generation").
      const auto room = static_cast<std::size_t>(kMaxReferenceImages - input.size() - (marked ? 1 : 0));
      for (std::size_t index = 0; index < std::min(request.references.size(), room); ++index) {
        input.append(image_part(request.references[index]));
      }
    }
    if (marked) {
      input.append(image_part(marked_copy(request.edit_image, request.edit_markup)));
    }
    input.append(text_part(request.prompt));
  }

  QJsonObject format{{QStringLiteral("type"), QStringLiteral("image")},
                     {QStringLiteral("mime_type"), QStringLiteral("image/png")}};
  // A split's background layer must stay opaque, so its request leaves the choice to the model.
  if (!request.upscale && !request.split_layers && request.background != QLatin1String("auto")) {
    format.insert(QStringLiteral("background"), request.background);
  }
  if (!request.upscale && !request.aspect_ratio.isEmpty()) {
    format.insert(QStringLiteral("aspect_ratio"), request.aspect_ratio);
  }
  if (!request.resolution.isEmpty()) {
    format.insert(QStringLiteral("image_size"), request.resolution);
  }

  QJsonObject config;
  if (request.upscale) {
    config.insert(QStringLiteral("image_config"), QJsonObject{{QStringLiteral("task"), QStringLiteral("upscale")}});
  } else if (request.quality != QLatin1String("auto")) {
    config.insert(QStringLiteral("thinking_level"), request.quality);
  }

  QJsonObject body{{QStringLiteral("model"), request.model},
                   {QStringLiteral("input"), input},
                   {QStringLiteral("response_format"), format},
                   {QStringLiteral("store"), false}};
  if (!config.isEmpty()) {
    body.insert(QStringLiteral("generation_config"), config);
  }
  return body;
}

QJsonObject describe_request_json(const QImage& image) {
  auto sent = image.convertToFormat(QImage::Format_RGBA8888);
  if (std::max(sent.width(), sent.height()) > openai::kDescribeMaxEdge) {
    sent = sent.convertToFormat(QImage::Format_RGBA8888_Premultiplied)
               .scaled(openai::kDescribeMaxEdge, openai::kDescribeMaxEdge, Qt::KeepAspectRatio, Qt::SmoothTransformation)
               .convertToFormat(QImage::Format_RGBA8888);
  }
  return {{QStringLiteral("model"), QString::fromLatin1(kDescribeModel)},
          {QStringLiteral("input"),
           QJsonArray{image_part(sent), text_part(QString::fromLatin1(openai::kDescribeInstructions))}},
          {QStringLiteral("store"), false}};
}

openai::GenerateResult parse_images_response(const QByteArray& body, QString* error) {
  openai::GenerateResult result;
  QJsonObject root;
  QString problem;
  const auto parts = output_parts(body, &root, &problem);
  for (const auto& entry : parts) {
    const auto part = entry.toObject();
    if (part.value(QStringLiteral("type")).toString() != QLatin1String("image")) {
      continue;
    }
    auto bytes = QByteArray::fromBase64(part.value(QStringLiteral("data")).toString().toLatin1());
    const auto image = QImage::fromData(bytes);
    if (image.isNull()) {
      continue;
    }
    result.images.push_back(image.convertToFormat(QImage::Format_RGBA8888));
    result.encoded.push_back(std::move(bytes));
  }
  const auto usage = root.value(QStringLiteral("usage")).toObject();
  result.input_tokens = usage.value(QStringLiteral("total_input_tokens")).toInteger();
  result.output_tokens = usage.value(QStringLiteral("total_output_tokens")).toInteger();
  result.total_tokens = usage.value(QStringLiteral("total_tokens")).toInteger();
  if (result.images.empty() && problem.isEmpty()) {
    auto text = output_text(parts).simplified();
    if (text.size() > 300) {
      text = text.left(300).trimmed() + QStringLiteral("...");
    }
    problem = text.isEmpty()
                  ? QCoreApplication::translate("patchy::ui::OpenAiImagesDialog", "Gemini's reply held no picture. Try rewording the prompt.")
                  : QCoreApplication::translate("patchy::ui::OpenAiImagesDialog", "Gemini answered without a picture: %1").arg(text);
  }
  if (error != nullptr) {
    *error = result.images.empty() ? problem : QString();
  }
  return result;
}

openai::DescribeResult parse_describe_response(const QByteArray& body, QString* error) {
  openai::DescribeResult result;
  QJsonObject root;
  QString problem;
  result.text = output_text(output_parts(body, &root, &problem));
  result.total_tokens = root.value(QStringLiteral("usage")).toObject().value(QStringLiteral("total_tokens")).toInteger();
  if (result.text.isEmpty() && problem.isEmpty()) {
    problem = QCoreApplication::translate("patchy::ui::OpenAiImagesDialog", "Gemini sent no description.");
  }
  if (error != nullptr) {
    *error = result.text.isEmpty() ? problem : QString();
  }
  return result;
}

QString api_error_message(const QByteArray& body, int http_status) {
  return error_line(parse_api_error(body), http_status);
}

openai::ErrorHelp api_error_help(const QByteArray& body, int http_status) {
  const auto error = parse_api_error(body);
  if (bad_key(error, http_status)) {
    return {QStringLiteral("https://aistudio.google.com/apikeys"), QCoreApplication::translate("patchy::ui::OpenAiImagesDialog", "Manage API keys")};
  }
  if (out_of_credit(error, http_status)) {
    return {QStringLiteral("https://aistudio.google.com/billing"), QCoreApplication::translate("patchy::ui::OpenAiImagesDialog", "Add credit")};
  }
  if (needs_billing(error, http_status)) {
    return {QStringLiteral("https://aistudio.google.com/billing"), QCoreApplication::translate("patchy::ui::OpenAiImagesDialog", "Set up billing")};
  }
  return {};
}

QStringList image_model_ids(const QByteArray& models_body, QString* error) {
  QStringList ids;
  const auto document = QJsonDocument::fromJson(models_body);
  if (!document.isObject()) {
    if (error != nullptr) {
      *error = QCoreApplication::translate("patchy::ui::OpenAiImagesDialog", "Gemini sent a reply Patchy could not read.");
    }
    return ids;
  }
  for (const auto& entry : document.object().value(QStringLiteral("models")).toArray()) {
    auto id = entry.toObject().value(QStringLiteral("name")).toString();
    if (id.startsWith(QStringLiteral("models/"))) {
      id.remove(0, 7);
    }
    if (id.contains(QStringLiteral("banana")) || id.contains(QStringLiteral("image"))) {
      ids.push_back(id);
    }
  }
  std::sort(ids.begin(), ids.end(), [](const QString& a, const QString& b) { return a > b; });
  return ids;
}

QString credential_name() { return QStringLiteral("com.rtsoft.patchy.gemini"); }

QString key_file_path() {
  return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/gemini-api-key");
}

std::unique_ptr<openai::KeyStore> make_key_store() {
  if (key_store_factory()) {
    return key_store_factory()();
  }
  return openai::make_system_key_store(credential_name(), key_file_path());
}

void set_key_store_factory_for_testing(std::function<std::unique_ptr<openai::KeyStore>()> factory) {
  key_store_factory() = std::move(factory);
}

QString environment_api_key() {
  return QProcessEnvironment::systemEnvironment().value(QStringLiteral("GEMINI_API_KEY")).trimmed();
}

Client::Client(QObject* owner) : owner_(owner), manager_(new QNetworkAccessManager(owner)), base_url_(default_base_url()) {
  const auto override_url = QProcessEnvironment::systemEnvironment().value(QStringLiteral("PATCHY_GEMINI_BASE_URL"));
  if (!override_url.isEmpty()) {
    base_url_ = QUrl(override_url);
  }
}

Client::~Client() { cancel(); }

QNetworkRequest Client::make_request(const QString& path) const {
  QUrl url = base_url_;
  auto base_path = url.path();
  while (base_path.endsWith(QLatin1Char('/'))) {
    base_path.chop(1);
  }
  url.setPath(base_path + path.section(QLatin1Char('?'), 0, 0));
  if (path.contains(QLatin1Char('?'))) {
    url.setQuery(path.section(QLatin1Char('?'), 1));
  }
  QNetworkRequest request(url);
  // In a header, never in the address, where a proxy could log it.
  request.setRawHeader("x-goog-api-key", api_key_.toUtf8());
  request.setRawHeader("Api-Revision", kApiRevision);
  request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::SameOriginRedirectPolicy);
  request.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::AlwaysNetwork);
  request.setTransferTimeout(kTransferTimeoutMs);
  return request;
}

std::uint64_t Client::begin() {
  cancel();
  active_ = true;
  last_help_ = {};
  return ++action_;
}

void Client::in_worker(std::uint64_t action, std::function<void()> work, std::function<void()> then) {
  // The worker owns copies of everything it reads; it deletes itself when done, whatever
  // happened to the action or the dialog meanwhile.
  auto* worker = QThread::create(std::move(work));
  QObject::connect(worker, &QThread::finished, worker, &QObject::deleteLater);
  QObject::connect(worker, &QThread::finished, owner_, [this, action, then = std::move(then)] {
    if (action == action_) {
      then();
    }
  });
  worker->start();
}

void Client::watch(std::uint64_t action, QNetworkReply* reply, const std::shared_ptr<Batch>& batch, BatchDone done) {
  replies_.emplace_back(reply);
  QObject::connect(reply, &QNetworkReply::finished, owner_, [this, action, reply, batch, done = std::move(done)] {
    reply->deleteLater();
    if (action != action_) {
      return;  // cancelled or replaced
    }
    const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const auto body = reply->readAll();
    if (status >= 200 && status < 300 && reply->error() == QNetworkReply::NoError) {
      batch->bodies.push_back(body);
    } else {
      ++batch->failed;
      if (batch->error.isEmpty()) {
        if (status > 0) {
          batch->help = api_error_help(body, status);
          batch->error = api_error_message(body, status);
        } else if (reply->error() == QNetworkReply::OperationCanceledError) {
          batch->error = QCoreApplication::translate("patchy::ui::OpenAiImagesDialog", "Google did not answer in time.");
        } else {
          batch->error = QCoreApplication::translate("patchy::ui::OpenAiImagesDialog", "Could not reach Google: %1").arg(reply->errorString());
        }
      }
    }
    if (--batch->waiting == 0) {
      replies_.clear();
      done(batch);
    }
  });
}

void Client::post(std::uint64_t action, int copies, std::function<QByteArray()> build_body, BatchDone done) {
  auto body = std::make_shared<QByteArray>();
  in_worker(
      action, [body, build = std::move(build_body)] { *body = build(); },
      [this, action, copies, body, done = std::move(done)] {
        auto batch = std::make_shared<Batch>();
        batch->waiting = copies;
        for (int copy = 0; copy < copies; ++copy) {
          auto request = make_request(QStringLiteral("/interactions"));
          request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
          watch(action, manager_->post(request, *body), batch, done);
        }
      });
}

void Client::list_models(std::function<void(QStringList)> done, std::function<void(QString)> failed) {
  const auto action = begin();
  auto batch = std::make_shared<Batch>();
  batch->waiting = 1;
  watch(action, manager_->get(make_request(QStringLiteral("/models?pageSize=1000"))), batch,
        [this, done = std::move(done), failed = std::move(failed)](const std::shared_ptr<Batch>& arrived) {
          active_ = false;
          last_help_ = arrived->help;
          auto error = arrived->error;
          auto ids = arrived->bodies.empty() ? QStringList() : image_model_ids(arrived->bodies.front(), &error);
          if (!error.isEmpty()) {
            failed(error);
            return;
          }
          done(std::move(ids));
        });
}

void Client::generate(const openai::GenerateRequest& request, std::function<void(openai::GenerateResult)> done,
                      std::function<void(QString)> failed) {
  const auto action = begin();
  const bool single = request.upscale || request.split_layers;
  const int copies = single ? 1 : std::clamp(request.count, 1, openai::kMaxImagesPerRequest);
  const bool clean = request.split_layers || request.background == QLatin1String("transparent");
  post(
      action, copies,
      [request] { return QJsonDocument(gemini::generation_request_json(request)).toJson(QJsonDocument::Compact); },
      [this, action, clean, split = request.split_layers, done = std::move(done),
       failed = std::move(failed)](const std::shared_ptr<Batch>& batch) {
        auto result = std::make_shared<openai::GenerateResult>();
        // Decoding a 4K or 8K PNG takes seconds, so it stays off the dialog's thread.
        in_worker(
            action,
            [batch, result, clean, split] {
              for (const auto& body : batch->bodies) {
                QString error;
                auto one = parse_images_response(body, &error);
                result->input_tokens += one.input_tokens;
                result->output_tokens += one.output_tokens;
                result->total_tokens += one.total_tokens;
                if (one.images.empty()) {
                  ++batch->failed;
                  if (batch->error.isEmpty()) {
                    batch->error = error;
                  }
                  continue;
                }
                // One picture answers one request; a split keeps every layer.
                const auto keep = split ? one.images.size() : std::size_t{1};
                for (std::size_t index = 0; index < keep; ++index) {
                  result->images.push_back(clean ? without_alpha_traces(one.images[index]) : one.images[index]);
                  result->encoded.push_back(std::move(one.encoded[index]));
                }
              }
            },
            [this, batch, result, done, failed] {
              active_ = false;
              last_help_ = batch->help;
              if (result->images.empty()) {
                failed(batch->error);
                return;
              }
              result->failed_count = batch->failed;
              result->failed_message = batch->error;
              done(std::move(*result));
            });
      });
}

void Client::describe(const QImage& image, std::function<void(openai::DescribeResult)> done,
                      std::function<void(QString)> failed) {
  const auto action = begin();
  post(
      action, 1, [image] { return QJsonDocument(describe_request_json(image)).toJson(QJsonDocument::Compact); },
      [this, done = std::move(done), failed = std::move(failed)](const std::shared_ptr<Batch>& batch) {
        active_ = false;
        last_help_ = batch->help;
        auto error = batch->error;
        openai::DescribeResult result;
        if (!batch->bodies.empty()) {
          result = parse_describe_response(batch->bodies.front(), &error);
        }
        if (!error.isEmpty()) {
          failed(error);
          return;
        }
        done(std::move(result));
      });
}

void Client::cancel() {
  ++action_;  // whatever is still being built, sent or decoded is dropped
  active_ = false;
  const auto replies = std::exchange(replies_, {});
  for (const auto& reply : replies) {
    if (!reply.isNull()) {
      reply->abort();
    }
  }
}

}  // namespace patchy::ui::gemini
