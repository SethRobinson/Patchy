// layer.findMatchingFonts and doc.findMatchingFonts (docs/font-matching.md, docs/scripting.md):
// Find Matching Font from a script. The reference is only the pixels of the area the call
// names; the text is the string the script passes (docs/legal-constraints-scanning.md, "Font
// matching").

#include "ui/script_api.hpp"
#include "ui/script_vector.hpp"

#include "ui/document_session.hpp"
#include "ui/font_matcher.hpp"
#include "ui/main_window.hpp"
#include "ui/main_window_shared.hpp"
#include "ui/ocr_recognition.hpp"
#include "ui/open_font_index.hpp"
#include "ui/script_engine.hpp"

#include <QJSEngine>
#include <QJsonArray>
#include <QJsonObject>

#include <cmath>
#include <exception>
#include <set>
#include <utility>

namespace patchy::ui {
namespace {

constexpr int kMaxScriptDimension = 30000;
constexpr int kMaxResults = 200;

struct ParsedOptions {
  std::optional<QRect> rect;
  int count = 20;
  std::optional<QStringList> families;
  bool open_fonts = false;
};

ParsedOptions parse_options(const QJSValue& options) {
  ParsedOptions parsed;
  const auto args = script_vector::object(options, true);
  script_vector::keys(args, {QStringLiteral("rect"), QStringLiteral("count"), QStringLiteral("families"),
                              QStringLiteral("openFonts")});
  if (args.contains(QStringLiteral("rect"))) {
    const auto rect = script_vector::child_object(args, QStringLiteral("rect"));
    script_vector::keys(rect, {QStringLiteral("x"), QStringLiteral("y"), QStringLiteral("width"), QStringLiteral("height")});
    parsed.rect = QRect(script_vector::integer(rect, QStringLiteral("x"), 0, -kMaxScriptDimension, kMaxScriptDimension),
                        script_vector::integer(rect, QStringLiteral("y"), 0, -kMaxScriptDimension, kMaxScriptDimension),
                        script_vector::integer(rect, QStringLiteral("width"), 0, 1, kMaxScriptDimension),
                        script_vector::integer(rect, QStringLiteral("height"), 0, 1, kMaxScriptDimension));
  }
  parsed.count = script_vector::integer(args, QStringLiteral("count"), 20, 1, kMaxResults);
  parsed.open_fonts = script_vector::boolean(args, QStringLiteral("openFonts"), false);
  if (args.contains(QStringLiteral("families"))) {
    const auto value = args.value(QStringLiteral("families"));
    if (!value.isArray()) {
      script_vector::invalid(QStringLiteral("families (an array of family names)"));
    }
    QStringList families;
    for (const auto& entry : value.toArray()) {
      if (!entry.isString()) {
        script_vector::invalid(QStringLiteral("families (an array of family names)"));
      }
      families.push_back(entry.toString());
    }
    parsed.families = families;
  }
  return parsed;
}

QJSValue find_matching_fonts_call(ScriptEngineHost& host, std::int64_t session_id, std::optional<LayerId> layer,
                                  const QString& text, const QJSValue& options) {
  ParsedOptions parsed;
  try {
    parsed = parse_options(options);
  } catch (const std::exception& error) {
    host.throw_js_error(
        ScriptEngineHost::tr("Invalid findMatchingFonts option: %1.").arg(QString::fromUtf8(error.what())));
    return QJSValue();
  }
  FontMatchRequest request;
  request.text = text;
  request.max_results = parsed.count;
  request.faces = font_match_faces();
  if (parsed.families.has_value()) {
    // Only the listed families (each name as app.listFonts() gives it), matched without case.
    std::set<QString> wanted;
    for (const auto& family : *parsed.families) {
      wanted.insert(family.trimmed().toCaseFolded());
    }
    std::erase_if(request.faces, [&](const FontMatchFace& face) {
      return wanted.count(face.family.toCaseFolded()) == 0;
    });
    request.open_families = parsed.families;
  }
  FontMatchOutcome outcome;
  if (const auto error =
          host.find_matching_fonts(session_id, layer, parsed.rect, std::move(request), parsed.open_fonts, outcome);
      !error.isEmpty()) {
    host.throw_js_error(error);
    return QJSValue();
  }
  auto& engine = *host.engine();
  const auto& document = script_vector::document(host, session_id);
  auto matches = engine.newArray(static_cast<quint32>(outcome.candidates.size()));
  for (std::size_t index = 0; index < outcome.candidates.size(); ++index) {
    const auto& candidate = outcome.candidates[index];
    auto entry = engine.newObject();
    entry.setProperty(QStringLiteral("family"), candidate.family);
    entry.setProperty(QStringLiteral("style"), candidate.style);
    entry.setProperty(QStringLiteral("difference"), std::round(candidate.cost * 10000.0) / 10000.0);
    const int pixels = std::max(1, static_cast<int>(std::lround(candidate.pixel_size)));
    entry.setProperty(QStringLiteral("pixelSize"), pixels);
    entry.setProperty(QStringLiteral("size"), text_pixels_to_points(pixels, document));
    entry.setProperty(QStringLiteral("tracking"), candidate.tracking);
    entry.setProperty(QStringLiteral("installed"), !candidate.is_open_font());
    matches.setProperty(static_cast<quint32>(index), entry);
  }
  auto value = engine.newObject();
  value.setProperty(QStringLiteral("matches"), matches);
  value.setProperty(QStringLiteral("fontsTried"), outcome.faces_tried);
  value.setProperty(QStringLiteral("fontsSkipped"), outcome.faces_skipped);
  return value;
}

}  // namespace

QString ScriptEngineHost::find_matching_fonts(std::int64_t session_id, std::optional<LayerId> layer,
                                              std::optional<QRect> rect, FontMatchRequest request,
                                              bool open_fonts, FontMatchOutcome& outcome) {
  auto* session = window_.session_with_id(session_id);
  if (session == nullptr) {
    return tr("The document is no longer open.");
  }
  QString error;
  const auto source = ocr_source_image(std::as_const(session->document), layer, rect, &error);
  if (!source.has_value()) {
    return error;
  }
  request.selection = source->image;
  std::shared_ptr<const OpenFontIndex> index;
  if (open_fonts) {
    // A script never starts the download: the user does, in the Find Matching Font window.
    index = OpenFontIndex::load();
    if (index == nullptr && open_font_index_present()) {
      return QObject::tr("The Google Fonts list is damaged. Delete it and download it again.");
    }
    if (index == nullptr) {
      return tr("The Google Fonts list is not on this computer. Get it in Type > Find Matching Font.");
    }
  }
  std::atomic<bool> cancel{false};
  const auto pump = [this, &cancel] {
    keep_alive_for_ui();
    if (engine()->isInterrupted()) {
      cancel.store(true);
    }
  };
  outcome = run_font_match(request, cancel, {}, pump);
  if (index != nullptr && !outcome.cancelled && outcome.error.isEmpty()) {
    outcome = merge_font_matches(std::move(outcome),
                                 index->match(request, cancel, {}, pump), request.max_results);
  }
  if (outcome.cancelled) {
    return tr("The script was interrupted.");
  }
  return outcome.error;
}

QJSValue ScriptLayerObject::findMatchingFonts(const QString& text, const QJSValue& options) {
  const ScriptApiCall api_call(host_);
  return find_matching_fonts_call(host_, session_id_, layer_id_, text, options);
}

QJSValue ScriptDocumentObject::findMatchingFonts(const QString& text, const QJSValue& options) {
  const ScriptApiCall api_call(host_);
  return find_matching_fonts_call(host_, session_id_, std::nullopt, text, options);
}

}  // namespace patchy::ui
