#pragma once
// Gemini Image Tools (docs/gemini-images.md): the request bodies, response parsing and network
// client for Google's Gemini API (Nano Banana 3), behind Plugins > Companions > Gemini Image
// Tools. The dialog, the key stores and the image geometry (context regions, padding, seams,
// animation sheets) are OpenAI Image Tools' own (openai_images.hpp, openai_images_dialog.hpp).
// Generation runs on Google's servers. The legal rules this code keeps are in
// docs/legal-constraints.md ("Prompt-driven image generation").
#include "ui/openai_images.hpp"

#include <QByteArray>
#include <QImage>
#include <QJsonObject>
#include <QPointer>
#include <QSize>
#include <QString>
#include <QStringList>
#include <QUrl>

#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

class QNetworkAccessManager;
class QNetworkReply;
class QNetworkRequest;

namespace patchy::ui::gemini {

// Google has "latest" aliases for its text models only, so the image model is pinned and
// Describe uses the alias, which Google moves to each new Flash model (Seth, 2026-12-22).
inline constexpr char kImageModel[] = "gemini-nano-banana-3";
inline constexpr char kDescribeModel[] = "gemini-flash-latest";
// The Interactions API revision these bodies are written for (the Api-Revision header).
inline constexpr char kApiRevision[] = "2026-05-20";
// A request takes up to 14 input images.
inline constexpr int kMaxReferenceImages = 14;
// Split Layers: Google returns 3 to 6 layers, the first of them the background.
inline constexpr int kMaxSplitElements = 5;

[[nodiscard]] QUrl default_base_url();

// The resolution tier ("1K" or "2K") that covers `pixels`, for a request whose result is scaled
// back to a region of the document: its own detail, no larger bill.
[[nodiscard]] QString resolution_for(QSize pixels);
// The aspect ratio Nano Banana 3 draws that is nearest `size`, for Create and Animate, which make
// a new picture. Never used with Expand (docs/legal-constraints.md).
[[nodiscard]] QString nearest_aspect_ratio(QSize size);

// Edit's fixed text. With a mask the prompt is the user's followed by kMaskInstructions, or
// kMaskPromptWhenEmpty alone. With reference images no mask is sent: the last image is a copy of
// image 1 with the selection outlined in red, and kMarkedCopyInstructions follows the prompt.
inline constexpr char kMaskInstructions[] =
    "Make this change only inside the masked area, matching the surrounding lighting, texture and perspective. Keep "
    "everything outside it exactly as it is.";
inline constexpr char kMaskPromptWhenEmpty[] =
    "Redraw the masked area so it continues the surrounding image naturally, with matching lighting, texture and "
    "perspective. Keep everything outside it exactly as it is.";
inline constexpr char kMarkedCopyInstructions[] =
    "Image 1 is the picture to edit. The last image is a copy of image 1 with the area to change outlined in red. Make "
    "the change in image 1, only inside that area, and keep everything outside it exactly as it is. The images between "
    "them are references, numbered from image 2. Do not draw the red outline in the finished image.";

// The aspect ratio to name in a Cut Out or Split Layers request, which Google advises so the
// result lines up with the source: the picture's own when Nano Banana 3 draws it, else empty (the
// answer then follows the picture sent). The picture is never placed in a frame of another shape
// to reach one of the model's (docs/legal-constraints.md, "Prompt-driven image generation").
[[nodiscard]] QString own_aspect_ratio(QSize size);
// Cut Out: the user's words inside a fixed instruction. The result is a picture with
// transparency; Patchy never turns it into a selection or a mask.
[[nodiscard]] QString cut_out_prompt(const QString& wanted);
// Split Layers: a fixed instruction naming the elements the user typed, back to front, or
// asking for the main foreground elements when there are none.
[[nodiscard]] QString split_layers_prompt(const QStringList& elements);
// The user's lines, trimmed, without empty ones.
[[nodiscard]] QStringList split_elements(const QString& text);

// Animate: the frames come as one sheet, in a grid whose shape Nano Banana 3 can draw
// (2x2, 3x2, 3x3, 4x3 or 4x4); the frame count rounds up to fill it.
[[nodiscard]] openai::SheetLayout sheet_layout(int frames);
[[nodiscard]] QString sheet_aspect_ratio(openai::SheetLayout layout);
// The smallest tier whose panels are at least `edge` px, up to 4K.
[[nodiscard]] QString sheet_resolution(openai::SheetLayout layout, int edge);

// Why an image of `size` cannot be upscaled to `resolution`, in the dialog's words; empty when
// it can (each side 16 to 16384 px, at most 8192x8192 px in all, at most 8:1, and at least a 2K
// picture for 8K).
[[nodiscard]] QString upscale_problem(QSize size, const QString& resolution);

// The mask Google expects: white where `mask` (openai::masked_edit_images) is transparent, black
// where it is opaque, same size, 8-bit gray.
[[nodiscard]] QImage hard_mask(const QImage& mask);
// `image` with alpha 5 and below set to fully transparent: the traces Nano Banana 3 leaves in
// empty areas.
[[nodiscard]] QImage without_alpha_traces(const QImage& image);

// The JSON body for POST /interactions. Never holds a mask and reference images together, and
// always asks Google not to store the request.
[[nodiscard]] QJsonObject generation_request_json(const openai::GenerateRequest& request);
[[nodiscard]] QJsonObject describe_request_json(const QImage& image);
// The pictures in a reply's model_output steps (never the drafts in its thought steps) and its
// token counts. Empty images with *error set when it holds none.
[[nodiscard]] openai::GenerateResult parse_images_response(const QByteArray& body, QString* error);
[[nodiscard]] openai::DescribeResult parse_describe_response(const QByteArray& body, QString* error);
// A plain-language line for an API error, and where the user can fix it.
[[nodiscard]] QString api_error_message(const QByteArray& body, int http_status);
[[nodiscard]] openai::ErrorHelp api_error_help(const QByteArray& body, int http_status);
// The image models in a GET /models body, without their "models/" prefix.
[[nodiscard]] QStringList image_model_ids(const QByteArray& models_body, QString* error);

// Where the key is remembered: as openai::KeyStore says, under "com.rtsoft.patchy.gemini" or in
// <per-user app data>/gemini-api-key (persisted identifiers).
[[nodiscard]] QString credential_name();
[[nodiscard]] QString key_file_path();
[[nodiscard]] std::unique_ptr<openai::KeyStore> make_key_store();
// Tests replace the store the dialog uses; pass nullptr to restore the system one.
void set_key_store_factory_for_testing(std::function<std::unique_ptr<openai::KeyStore>()> factory);
// GEMINI_API_KEY from the environment, trimmed.
[[nodiscard]] QString environment_api_key();

// The Gemini REST API. The base URL is https://generativelanguage.googleapis.com/v1beta unless
// PATCHY_GEMINI_BASE_URL names another. The API returns one picture per request, so variations
// go out as that many requests at once; the ones that arrive are kept when others fail.
class Client final : public openai::ImageClient {
 public:
  explicit Client(QObject* owner);
  ~Client() override;

  void set_base_url(const QUrl& url) override { base_url_ = url; }
  void set_api_key(const QString& key) override { api_key_ = key.trimmed(); }
  [[nodiscard]] bool busy() const override { return active_; }

  void list_models(std::function<void(QStringList)> done, std::function<void(QString)> failed) override;
  void generate(const openai::GenerateRequest& request, std::function<void(openai::GenerateResult)> done,
                std::function<void(QString)> failed) override;
  void describe(const QImage& image, std::function<void(openai::DescribeResult)> done,
                std::function<void(QString)> failed) override;
  void cancel() override;
  [[nodiscard]] openai::ErrorHelp last_error_help() const override { return last_help_; }

 private:
  // The replies to one action: the bodies that arrived, and the first failure.
  struct Batch {
    int waiting{0};
    int failed{0};
    std::vector<QByteArray> bodies;
    QString error;
    openai::ErrorHelp help;
  };
  using BatchDone = std::function<void(const std::shared_ptr<Batch>&)>;

  [[nodiscard]] QNetworkRequest make_request(const QString& path) const;
  // Starts an action: the running one is cancelled, and its number is returned.
  std::uint64_t begin();
  // Runs `work` on a worker thread, then `then` on the owner's, unless the action ended meanwhile.
  void in_worker(std::uint64_t action, std::function<void()> work, std::function<void()> then);
  void watch(std::uint64_t action, QNetworkReply* reply, const std::shared_ptr<Batch>& batch, BatchDone done);
  // Builds the body on a worker thread and posts it `copies` times to /interactions.
  void post(std::uint64_t action, int copies, std::function<QByteArray()> build_body, BatchDone done);

  QObject* owner_;
  QNetworkAccessManager* manager_;
  std::vector<QPointer<QNetworkReply>> replies_;
  bool active_{false};
  std::uint64_t action_{0};  // bumped by every action and cancel: anything older is dropped
  QUrl base_url_;
  QString api_key_;
  openai::ErrorHelp last_help_;
};

}  // namespace patchy::ui::gemini
