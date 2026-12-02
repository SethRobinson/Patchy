#include "ui/mcp_session.hpp"
#include "ui/mcp_activity.hpp"
#include "ui/ai_control_paths.hpp"
#include "ui/connector_freshness.hpp"
#include "ui/localization.hpp"
#include "ui/main_window.hpp"
#include "ui/script_engine.hpp"
#include "ui/background_workers.hpp"
#include <QApplication>
#include <QBuffer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStatusBar>
#include <QTimer>
#include <QUuid>
#include <QElapsedTimer>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <csignal>
#include <mutex>
#include <optional>
#include <thread>
#include <stdexcept>
#ifdef Q_OS_WIN
#include <fcntl.h>
#include <io.h>
#endif

namespace patchy::ui {
void configure_owned_mcp_workspace(MainWindow& window, bool visible) {
  window.set_cli_automation_mode(!visible);
  qApp->setQuitOnLastWindowClosed(visible);
}

namespace {

// Shared with Help > Set up AI Control so the connector and the dialog agree on
// the installed layout.
QString kit_directory() { return ui::ai_control_skill_directory(); }

QJsonObject schema(const QJsonObject& properties = {}, const QJsonArray& required = {}) {
  return {{"type", "object"}, {"properties", properties}, {"required", required}, {"additionalProperties", false}};
}

}  // namespace

QJsonArray mcp_tool_catalog() {
  const QJsonObject str{{"type", "string"}};
  const auto tool = [](const char* name, const QString& description, const QJsonObject& input, bool read) {
    return QJsonObject{{"name", QLatin1String(name)}, {"description", description}, {"inputSchema", input},
      {"annotations", QJsonObject{{"readOnlyHint", read}, {"destructiveHint", !read}, {"openWorldHint", !read}}}};
  };
  return {
    tool("get_info", QStringLiteral("Discover Patchy versions, capabilities, and the installed control skill."), schema(), true),
    tool("get_help", QStringLiteral("Read the scripting API, workflow, or a runnable example. Use before writing scripts."),
         schema({{"topic", QJsonObject{{"type", "string"}, {"enum", QJsonArray{"workflow", "api", "guide", "pixel-art", "painting", "edit-document", "reference-art", "vector-art", "edit-shape", "paths-masks", "painting-guide", "brush-swatches", "fur-strokes", "wet-paint", "brush-library", "timed-brush"}}}}}), true),
    tool("get_state", QStringLiteral("Inspect open documents, stable IDs, layers, selections, and undo availability."), schema(), true),
    tool("execute_script", QStringLiteral("Run JavaScript in the persistent workspace. Use patchy.setResult(value) for a JSON result. Globals reset each run; documents persist. Normally edits form one undo step per document; Slow mode separates strokes and edits. Errors can leave partial edits. Scripts are trusted and can access files."),
         schema({{"code", str}, {"expectedState", str}, {"name", str}, {"args", QJsonObject{{"type", "object"}, {"additionalProperties", str}}}}, {"code"}), false),
    tool("draw_strokes", QStringLiteral("Paint a batch through the native Brush, Eraser, or Mixer Brush. Read get_help(painting-guide) for tips, dynamics, pen inputs, and timed strokes. Coordinates are document pixels. Normally the batch is one undo step; Slow mode gives each stroke its own step."),
         schema({{"documentId", str}, {"expectedState", str}, {"layerId", str}, {"strokes", QJsonObject{{"type", "array"}, {"minItems", 1}, {"maxItems", 1000}, {"items", QJsonObject{{"type", "object"}}}}}},
                {"documentId", "layerId", "strokes"}), false),
    tool("get_preview", QStringLiteral("Return a fresh canvas PNG image and coordinate metadata, or a capture of the connected Patchy window. No save path or document state changes."),
         schema({{"documentId", str}, {"target", QJsonObject{{"type", "string"}, {"enum", QJsonArray{"canvas", "window"}}}},
                 {"options", QJsonObject{{"type", "object"}}}}), true),
    tool("undo", QStringLiteral("Undo one edit in the named document."), schema({{"documentId", str}, {"expectedState", str}}, {"documentId"}), false),
    tool("redo", QStringLiteral("Redo one edit in the named document."), schema({{"documentId", str}, {"expectedState", str}}, {"documentId"}), false)
  };
}

QJsonObject mcp_initialize_result(const QJsonObject& params) {
  const auto requested = params["protocolVersion"].toString();
  return {{"protocolVersion", requested == "2025-06-18" ? requested : QStringLiteral("2025-11-25")},
        {"capabilities", QJsonObject{{"tools", QJsonObject{}},
                                     {"experimental", QJsonObject{{"patchy/events", QJsonObject{}},
                                                                  {"patchy/companion", QJsonObject{{"minProtocol", kCompanionProtocolMin},
                                                                                                   {"maxProtocol", kCompanionProtocolMax}}}}}}},
        {"serverInfo", QJsonObject{{"name", "patchy"}, {"version", QCoreApplication::applicationVersion()}}},
        {"instructions", QStringLiteral("Read get_info to identify the workspace: isolated, or the user's open Patchy window with --attach. Read get_help(workflow) and get_help(api). In attached mode every mutating tool requires expectedState from a fresh get_state or preview. If state is stale, inspect again before editing. Use document/layer IDs, batch edits, inspect get_preview, and save checkpoints. JS globals reset between calls. Requests are serialized; failed scripts may leave undoable edits.")}};
}

QJsonObject mcp_help_result(const QJsonObject& args) {
  const auto topic = args["topic"].toString("workflow");
  const QMap<QString, QString> files{{"workflow", "references/workflow.md"}, {"api", "references/patchy.d.ts"},
    {"guide", "references/scripting-guide.md"}, {"pixel-art", "scripts/pixel-art.js"},
    {"painting", "scripts/painting.js"}, {"edit-document", "scripts/edit-document.js"},
    {"reference-art", "references/reference-art.md"}, {"vector-art", "scripts/vector-art.js"},
    {"edit-shape", "scripts/edit-shape.js"}, {"paths-masks", "scripts/paths-masks.js"},
    {"painting-guide", "references/painting.md"}, {"brush-swatches", "scripts/brush-swatches.js"},
    {"fur-strokes", "scripts/fur-strokes.js"},
    {"wet-paint", "scripts/wet-paint.js"}, {"brush-library", "scripts/brush-library.js"}, {"timed-brush", "scripts/timed-brush.js"}};
  if (!files.contains(topic) || kit_directory().isEmpty()) { throw std::runtime_error(QStringLiteral("The requested control-kit resource is unavailable.").toStdString()); }
  QFile file(kit_directory() + '/' + files.value(topic));
  if (!file.open(QIODevice::ReadOnly)) { throw std::runtime_error(QStringLiteral("Could not read the control-kit resource.").toStdString()); }
  return {{"topic", topic}, {"text", QString::fromUtf8(file.readAll())}};
}

// JSON-RPC (MCP 2025-11-25, with 2025-06-18 compatibility). The input
// thread only touches protocol state and the host's thread-safe interrupt gate.
// All document work and replies to document operations run on the Qt thread.
struct McpSession::Impl final : public QObject {
 public:
  Impl(MainWindow& window, bool attached, Output output)
      : app_(*qApp), window_(window), host_(window.script_engine_host()),
        attached_(attached), output_(std::move(output)),
        activity_(std::make_unique<McpActivity>(window, [this] { cancel_current(); })) {
    connect(&host_, &ui::ScriptEngineHost::message_emitted, this, [this](int kind, const QString& text) {
      if (script_pending_ && logs_.size() < 1000) {
        // Wire text carries no direction isolates (docs/localization.md, "Right-to-left languages").
        logs_.append(QJsonObject{{"level", kind == 2 ? "error" : kind == 1 ? "warning" : "info"}, {"text", without_direction_isolates(text).left(16000)}});
      }
    });
    connect(&host_, &ui::ScriptEngineHost::run_state_changed, this, [this] {
      if (script_pending_ && !host_.run_active()) { finish_script(); }
    });
    connect(&host_, &ui::ScriptEngineHost::painting_progress, this, [this](const QString& text) {
      if (script_pending_) activity_->set_operation(text, true);
    });
    events_timer_.setInterval(100);
    connect(&events_timer_, &QTimer::timeout, this, [this] { poll_events(); });
  }

  ~Impl() override { shutdown(); }

  void connect_from_any_thread() {
    closed_ = false;
    ready_ = false;
    disconnected_ = false;
    QMetaObject::invokeMethod(this, [this] {
      if (disconnected_) { shutdown(); return; }
      initialized_ = false;
      stop_events();
      nonce_ = QUuid::createUuid().toString(QUuid::WithoutBraces);
      cancelled_ = false;
      release_request();
      ready_ = true;
    }, Qt::QueuedConnection);
  }

  void shutdown() {
    stop_events();
    if (owns_run_) { host_.stop_active_run(); }
    activity_->set_disconnected();
    ready_ = false;
    closed_ = true;
  }

  void disconnect_from_any_thread() {
    ready_ = false;
    if (disconnected_.exchange(true)) { return; }
    {
      const std::lock_guard lock(request_mutex_);
      if (owns_run_) { cancelled_ = true; host_.interrupt_from_any_thread(); }
    }
    QMetaObject::invokeMethod(this, [this] {
      if (owns_run_) { host_.stop_active_run(); }
      if (!owns_run_) { shutdown(); }
    }, Qt::QueuedConnection);
  }

  void cancel_current(const QJsonValue& expected = QJsonValue(QJsonValue::Undefined)) {
    const std::lock_guard lock(request_mutex_);
    if (!busy_ || (!expected.isUndefined() && expected != active_id_)) { return; }
    cancelled_ = true;
    if (owns_run_) { host_.interrupt_from_any_thread(); }
    QMetaObject::invokeMethod(this, [this, request_id = active_id_] {
      bool stop = false;
      {
        const std::lock_guard request_lock(request_mutex_);
        stop = busy_ && active_id_ == request_id && cancelled_ && owns_run_;
      }
      if (stop) { host_.stop_active_run(); }
    }, Qt::QueuedConnection);
  }

  void send(const QJsonObject& message) {
    if (!disconnected_) { output_(QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n'); }
  }

  QJsonObject state() const {
    auto result = host_.automation_state();
    result["stateToken"] = state_token(false);  // the brush folders were just read
    return result;
  }

  QString state_token(bool refresh_brushes) const {
    return nonce_ + '/' + host_.automation_fingerprint(refresh_brushes);
  }

  void rpc_error(const QJsonValue& id, int code, const QString& message) {
    send({{"jsonrpc", "2.0"}, {"id", id}, {"error", QJsonObject{{"code", code}, {"message", message}}}});
  }

  void reply(const QJsonValue& id, const QJsonObject& result) {
    send({{"jsonrpc", "2.0"}, {"id", id}, {"result", result}});
  }

  void tool_reply(const QJsonValue& id, QJsonObject data, bool error = false, QJsonArray content = {}) {
    QJsonArray notice;
    // An owned connector that an update left behind says so (connector_freshness.hpp). The
    // attached proxy adds its own; this session then runs inside the current Patchy.
    if (!attached_) { add_connector_update_notice(data, notice); }
    content.append(QJsonObject{{"type", "text"}, {"text", QString::fromUtf8(QJsonDocument(data).toJson(QJsonDocument::Compact))}});
    for (const auto& item : notice) { content.append(item); }
    reply(id, {{"isError", error}, {"structuredContent", data}, {"content", content}});
  }

  void release_request() {
    const std::lock_guard lock(request_mutex_);
    active_id_ = QJsonValue();
    busy_ = false;
  }

  void complete_tool(const QJsonValue& id, QJsonObject data, bool error = false, QJsonArray content = {}) {
    activity_->finish_operation();
    // Let a client submit its next request as soon as it receives this reply.
    release_request();
    tool_reply(id, std::move(data), error, std::move(content));
  }

  void receive_line(const QByteArray& line) {
    if (line.size() > 16 * 1024 * 1024) {
      rpc_error(QJsonValue(QJsonValue::Null), -32700, QStringLiteral("The request exceeds 16 MiB."));
      return;
    }
    QJsonParseError parse_error;
    const auto doc = QJsonDocument::fromJson(line, &parse_error);
    if (parse_error.error != QJsonParseError::NoError || !doc.isObject()) {
      rpc_error(QJsonValue(QJsonValue::Null), -32700, QStringLiteral("Invalid JSON-RPC message.")); return;
    }
    const auto message = doc.object();
    const auto method = message["method"].toString();
    const auto id = message.value("id");
    if (message["jsonrpc"] != "2.0" || method.isEmpty() ||
        (!id.isUndefined() && !id.isDouble() && !id.isString())) {
      rpc_error(QJsonValue(QJsonValue::Null), -32600, QStringLiteral("Invalid JSON-RPC message.")); return;
    }
    if (method == "notifications/cancelled") {
      const auto request = message["params"].toObject().value("requestId");
      if (!request.isUndefined()) { cancel_current(request); }
      return;
    }
    if (method == "tools/call" && !id.isUndefined()) {
      const std::lock_guard lock(request_mutex_);
      if (busy_) {
        tool_reply(id, {{"error", "busy"}, {"message", QStringLiteral("Another operation is running. Wait for its reply before retrying.")}}, true);
        return;
      }
      busy_ = true; cancelled_ = false; active_id_ = id;
    }
    QMetaObject::invokeMethod(this, [this, message] { handle(message); }, Qt::QueuedConnection);
  }

  std::int64_t document_id(const QJsonObject& args, bool optional = false) {
    const auto value = args.value("documentId");
    if (optional && value.isUndefined() && host_.active_session_id()) { return host_.active_session_id(); }
    bool ok = false;
    const auto id = value.toString().toLongLong(&ok);
    if (!value.isString() || !ok || !host_.session_document_const(id)) {
      throw std::runtime_error(QStringLiteral("Unknown document ID.").toStdString());
    }
    return id;
  }

  void handle(const QJsonObject& message) {
    if (disconnected_) { return; }
    const auto method = message["method"].toString();
    const auto id = message.value("id");
    if (id.isUndefined()) { return; }
    if (method == "initialize") {
      if (initialized_) { rpc_error(id, -32600, QStringLiteral("The MCP connection is already initialized.")); return; }
      initialized_ = true;
      activity_->set_connected(message["params"].toObject()["clientInfo"].toObject()["name"].toString(QStringLiteral("MCP")));
      reply(id, mcp_initialize_result(message["params"].toObject()));
      start_events(message["params"].toObject()["capabilities"].toObject()["experimental"].toObject());
      return;
    }
    if (method == "ping") { reply(id, {}); return; }
    if (!initialized_) {
      if (method == "tools/call") { release_request(); }
      rpc_error(id, -32600, QStringLiteral("Initialize the MCP connection first."));
      return;
    }
    if (method == "tools/list") { reply(id, {{"tools", mcp_tool_catalog()}}); return; }
    if (method != "tools/call") { rpc_error(id, -32601, QStringLiteral("Unknown MCP method.")); return; }
    try {
      {
        const std::lock_guard lock(request_mutex_);
        if (cancelled_ || disconnected_) { throw std::runtime_error(QStringLiteral("Operation cancelled.").toStdString()); }
      }
      const auto params = message["params"].toObject();
      const auto name = params["name"].toString();
      const auto args_value = params.value("arguments");
      if (!args_value.isUndefined() && !args_value.isObject()) { throw std::runtime_error(QStringLiteral("Tool arguments must be an object.").toStdString()); }
      const auto args = args_value.toObject();
      QJsonObject tool;
      for (const auto& entry : mcp_tool_catalog()) { if (entry.toObject()["name"] == name) { tool = entry.toObject(); break; } }
      if (tool.isEmpty()) { release_request(); rpc_error(id, -32602, QStringLiteral("Unknown tool.")); return; }
      const auto input = tool["inputSchema"].toObject();
      const auto properties = input["properties"].toObject();
      for (auto it = args.begin(); it != args.end(); ++it) {
        const auto type = properties[it.key()].toObject()["type"].toString();
        if (!properties.contains(it.key()) || (type == "string" && !it->isString()) ||
            (type == "object" && !it->isObject()) || (type == "array" && !it->isArray())) {
          throw std::runtime_error(QStringLiteral("Invalid tool argument: %1").arg(it.key()).toStdString());
        }
      }
      for (const auto& required : input["required"].toArray()) {
        if (!args.contains(required.toString())) { throw std::runtime_error(QStringLiteral("Missing tool argument: %1").arg(required.toString()).toStdString()); }
      }
      const bool editing = name == "execute_script" || name == "draw_strokes" || name == "undo" || name == "redo";
      if (name != "get_info" && name != "get_help" && !host_.automation_ready()) {
        complete_tool(id, {{"error", "busy"}, {"message", QStringLiteral("Finish the current gesture, text edit, transform, dialog, or script before using AI control.")}}, true);
        return;
      }
      if (name != "get_info" && name != "get_help" && host_.document_processing_wait_active()) {
        // Otherwise ready, but a canvas processing wait (a menu command's render or undo
        // snapshot) pumps posted events while a worker reads the live document: running
        // this tool now would edit or re-render it under that worker. Re-queue until the
        // wait ends (docs/ai-control.md#processing-waits).
        QTimer::singleShot(16, this, [this, message] { handle(message); });
        return;
      }
      if (editing && (attached_ || args.contains("expectedState"))) {
        const auto current = state();
        if (args["expectedState"].toString().isEmpty() || args["expectedState"] != current["stateToken"]) {
          complete_tool(id, {{"error", "stale_state"}, {"message", QStringLiteral("The workspace changed or expectedState is missing. Inspect the current document and preview before retrying an edit.")}, {"state", current}}, true);
          return;
        }
      }
      const QMap<QString, QString> operations{
        {"get_info", QCoreApplication::translate("patchy::ui::McpActivity", "Connection details")},
        {"get_help", QCoreApplication::translate("patchy::ui::McpActivity", "Instructions")},
        {"get_state", QCoreApplication::translate("patchy::ui::McpActivity", "Document state")},
        {"get_preview", QCoreApplication::translate("patchy::ui::McpActivity", "Preview")},
        {"draw_strokes", QCoreApplication::translate("patchy::ui::McpActivity", "Painting")},
        {"undo", QCoreApplication::translate("patchy::ui::McpActivity", "Undo")},
        {"redo", QCoreApplication::translate("patchy::ui::McpActivity", "Redo")},
        {"execute_script", QCoreApplication::translate("patchy::ui::McpActivity", "Script")}};
      activity_->set_operation(name == "execute_script" ? args["name"].toString(operations[name]) : operations[name], editing);
      if (name == "get_info") {
        const bool offscreen = QGuiApplication::platformName() == QStringLiteral("offscreen");
        QJsonObject info{{"version", app_.applicationVersion()}, {"apiVersion", 1}, {"mode", offscreen ? "offscreen" : "visible"},
          {"platform", QGuiApplication::platformName()}, {"windowVisible", !offscreen && window_.isVisible()},
          {"skillDirectory", kit_directory()}, {"capabilities", QJsonArray{"persistentDocuments", "javascript", "brush", "eraser", "pressure", "seededDynamics", "pixels", "preview", "undo", "redo", "vectorShapes", "vectorPaths", "vectorMasks", "vectorPaints",
            "brushTips", "brushPresets", "brushDynamics", "wetEdges", "mixerBrush", "penPose", "strokeSmoothing", "timedAirbrush", "brushLibraryWrites", "slowMode", "pauseAutomation", "palettes", "paletteColorNames", "indexedPng", "pixelExchange", "companionEvents"}},
          {"scriptTrust", "applicationPrivileges"}, {"workspaceAvailable", true}, {"liveWindowAttachment", attached_},
          {"workspace", attached_ ? "attached" : "isolated"}, {"requiresExpectedState", attached_},
          {"processId", QString::number(QCoreApplication::applicationPid())},
          {"companionProtocol", QJsonObject{{"min", kCompanionProtocolMin}, {"max", kCompanionProtocolMax}}}};
        // Where the window is, so a companion can keep its panel beside it (docs/companions.md).
        // Only a Windows HWND can make another process's window an owned window.
        const auto frame = window_.frameGeometry();
        QJsonObject main_window{{"geometry", QJsonObject{{"x", frame.x()}, {"y", frame.y()},
                                                          {"width", frame.width()}, {"height", frame.height()}}},
                                {"minimized", window_.isMinimized()}};
#ifdef Q_OS_WIN
        main_window.insert("nativeId", QString::number(static_cast<qulonglong>(window_.winId())));
#endif
        info.insert("mainWindow", main_window);
        // An owned connector's own update check (connector_freshness.hpp); the attached
        // Patchy shows its user the update prompt itself.
        if (!attached_ && !connector_update_available().isEmpty()) { info.insert("updateAvailable", connector_update_available()); }
        complete_tool(id, std::move(info));
      } else if (name == "get_help") {
        complete_tool(id, mcp_help_result(args));
      } else if (name == "get_state") {
        complete_tool(id, state());
      } else if (name == "get_preview") {
        const auto target = args["target"].toString("canvas");
        QJsonObject metadata;
        QImage image;
        if (target == "canvas") {
          image = host_.render_preview(document_id(args, true), args["options"].toObject(), &metadata);
        } else if (target == "window") {
          if (args.contains("options") || args.contains("documentId")) { throw std::runtime_error(QStringLiteral("Window previews do not accept document or canvas options.").toStdString()); }
          QApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
          image = window_.grab().toImage();
          metadata = {{"target", "window"}, {"offscreen", QGuiApplication::platformName() == QStringLiteral("offscreen")}, {"width", image.width()}, {"height", image.height()}};
        } else { throw std::runtime_error(QStringLiteral("Unknown preview target.").toStdString()); }
        QByteArray png;
        QBuffer buffer(&png);
        buffer.open(QIODevice::WriteOnly);
        if (image.isNull() || !image.save(&buffer, "PNG")) { throw std::runtime_error(QStringLiteral("Could not render the preview.").toStdString()); }
        metadata["stateToken"] = state()["stateToken"];
        complete_tool(id, metadata, false, {QJsonObject{{"type", "image"}, {"mimeType", "image/png"}, {"data", QString::fromLatin1(png.toBase64())}}});
      } else if (name == "undo" || name == "redo") {
        const bool changed = host_.restore_session_history(document_id(args), name == "redo");
        complete_tool(id, {{"changed", changed}, {"state", state()}});
      } else {
        QString code = args["code"].toString();
        if (name == "draw_strokes") {
          (void)document_id(args);
          const auto quoted = [](const QJsonValue& value) {
            auto bytes = QJsonDocument(QJsonArray{value}).toJson(QJsonDocument::Compact);
            return QString::fromUtf8(bytes.mid(1, bytes.size() - 2));
          };
          code = "app.getDocument(" + quoted(args["documentId"]) + ").getLayer(" + quoted(args["layerId"]) + ").drawStrokes(" + quoted(args["strokes"]) + ");";
        }
        if (code.isEmpty() || code.size() > 4 * 1024 * 1024) { throw std::runtime_error(QStringLiteral("Script source must contain 1 to 4194304 characters.").toStdString()); }
        ui::ScriptEngineHost::RunOptions options;
        options.name = args["name"].toString(name);
        options.path = QDir::current().absoluteFilePath("patchy-agent.js");
        options.unattended = true;
        const auto script_args = args["args"].toObject();
        for (auto it = script_args.begin(); it != script_args.end(); ++it) {
          if (!it->isString()) { throw std::runtime_error(QStringLiteral("Script argument values must be strings.").toStdString()); }
          options.args.append(it.key() + '=' + it->toString());
        }
        logs_ = {}; script_pending_ = true; script_id_ = id;
        previous_connector_mode_ = host_.connector_mode();
        host_.set_connector_mode(true);
        pump_clock_.start();
        host_.set_connector_progress_callback([this] {
          if (pump_clock_.elapsed() >= 50) {
            pump_clock_.restart();
            // McpActivity filters manual edits while allowing its Stop button.
            // ScriptEngineHost already prevents callback/engine reentrancy.
            QApplication::processEvents(QEventLoop::AllEvents, 8);
          }
        });
        {
          const std::lock_guard lock(request_mutex_);
          host_.clear_external_interrupt();
          owns_run_ = true;
          if (cancelled_ || disconnected_) { host_.interrupt_from_any_thread(); }
        }
        if (!host_.run_source(code, std::move(options)) && script_pending_ && !host_.run_active()) { finish_script(); }
        return;  // run_state_changed completes the response, including timers.
      }
    } catch (const std::exception& e) {
      complete_tool(id, {{"error", cancelled_ ? "cancelled" : "operation_failed"}, {"message", without_direction_isolates(QString::fromUtf8(e.what()))}}, true);
    }
  }

  void post_event(const QJsonObject& event) {
    // A declared companion receives its own commands even without the event stream.
    const bool command = event["type"] == "companionCommand" && !companion_id_.isEmpty();
    if (!initialized_ || disconnected_ || (!events_ && !command)) { return; }
    send({{"jsonrpc", "2.0"}, {"method", "notifications/patchy/event"}, {"params", event}});
  }

  void start_events(const QJsonObject& experimental) {
    // `patchy/companion` is {id, name, version, minProtocol, maxProtocol}; a bare string is the id.
    const auto declared = experimental.value("patchy/companion");
    const auto companion = declared.toObject();
    companion_id_ = (declared.isString() ? declared.toString() : companion["id"].toString()).left(128);
    if (declared.isObject()) {
      const int min_protocol = companion["minProtocol"].toInt(kCompanionProtocolMin);
      const int max_protocol = companion["maxProtocol"].toInt(min_protocol);
      if (min_protocol > kCompanionProtocolMax || max_protocol < kCompanionProtocolMin) {
        // The companion compares get_info itself and stops; this tells the artist why.
        const auto name = companion["name"].toString(companion_id_).left(80);
        window_.statusBar()->showMessage(
            min_protocol > kCompanionProtocolMax
                ? QCoreApplication::translate("patchy::ui::McpSession", "%1 needs a newer version of Patchy").arg(name)
                : QCoreApplication::translate("patchy::ui::McpSession", "%1 is too old for this version of Patchy; update it").arg(name),
            10000);
      }
    }
    const auto requested = experimental.value("patchy/events");
    events_ = requested.isObject() || requested.toBool(false);
    if (!events_) { return; }
    observe(true, true);
    events_timer_.start();
  }

  void stop_events() {
    events_timer_.stop();
    events_ = false;
    companion_id_.clear();
    event_documents_.clear();
    event_active_ = 0;
    event_selection_.reset();
    event_token_.clear();
    event_ticks_ = 0;
  }

  void poll_events() {
    // Never inside a script run: its own pumped events would report half-finished state.
    if (!events_ || !initialized_ || disconnected_ || host_.run_active()) { return; }
    observe(++event_ticks_ % 5 == 0, false);
  }

  // Selection, documents and the active tab every tick (no layer data); the state token,
  // which serializes the layer tree, every fifth tick. `quiet` records without sending.
  void observe(bool full, bool quiet) {
    const auto documents = host_.session_ids();
    for (const auto previous : event_documents_) {
      if (!quiet && std::find(documents.begin(), documents.end(), previous) == documents.end()) {
        post_event({{"type", "documentClosed"}, {"documentId", QString::number(previous)}});
      }
    }
    event_documents_ = documents;
    const auto active = host_.active_session_id();
    const auto document_value = [](std::int64_t id) {
      return id != 0 ? QJsonValue(QString::number(id)) : QJsonValue(QJsonValue::Null);
    };
    const bool switched = active != event_active_;
    if (switched) {
      event_active_ = active;
      if (!quiet) { post_event({{"type", "activeDocumentChanged"}, {"documentId", document_value(active)}}); }
    }
    std::optional<QRect> selection;
    if (active != 0 && host_.has_selection(active)) { selection = host_.selection_region(active).boundingRect(); }
    if (switched || selection != event_selection_) {
      event_selection_ = selection;
      if (!quiet) {
        post_event({{"type", "selectionChanged"}, {"documentId", document_value(active)},
                    {"bounds", selection ? QJsonValue(QJsonObject{{"x", selection->x()}, {"y", selection->y()},
                                                                  {"width", selection->width()},
                                                                  {"height", selection->height()}})
                                         : QJsonValue(QJsonValue::Null)}});
      }
    }
    if (full) {
      // The token alone, without reading the brush folders: a preset saved in Patchy bumps the
      // library revision anyway, and the next get_state picks up files changed elsewhere.
      const auto token = state_token(false);
      if (token != event_token_) {
        const bool first = event_token_.isEmpty();
        event_token_ = token;
        if (!quiet && !first) { post_event({{"type", "stateChanged"}, {"stateToken", token}}); }
      }
    }
  }

  void finish_script() {
    script_pending_ = false;
    {
      const std::lock_guard lock(request_mutex_);
      owns_run_ = false;
      // Cancellation belongs to this request, not the user's next local run.
      host_.clear_external_interrupt();
    }
    host_.set_connector_progress_callback({});
    host_.set_connector_mode(previous_connector_mode_);
    const bool failed = cancelled_ || host_.last_run_had_error();
    complete_tool(script_id_, {{"result", host_.last_result()}, {"logs", logs_},
        {"status", cancelled_ ? "cancelled" : failed ? "failed" : "done"},
        {"state", state()}}, failed);
    if (disconnected_) { shutdown(); }
  }

  QApplication& app_;
  ui::MainWindow& window_;
  ui::ScriptEngineHost& host_;
  bool attached_;
  Output output_;
  std::unique_ptr<McpActivity> activity_;
  QString nonce_;
  QElapsedTimer pump_clock_;
  bool previous_connector_mode_{false};
  // Companion events (UI thread only).
  QTimer events_timer_;
  bool events_{false};
 public:
  QString companion_id_;
 private:
  std::vector<std::int64_t> event_documents_;
  std::int64_t event_active_{0};
  std::optional<QRect> event_selection_;
  QString event_token_;
  int event_ticks_{0};
  std::atomic<bool> owns_run_{false};
 public:
  std::atomic<bool> ready_{false};
  std::atomic<bool> closed_{true};
 private:
  std::mutex request_mutex_;
  bool busy_{false};  // guarded by request_mutex_
  QJsonValue active_id_;
  std::atomic<bool> cancelled_{false};
  std::atomic<bool> disconnected_{true};
  bool initialized_{false};
  bool script_pending_{false};
  QJsonValue script_id_;
  QJsonArray logs_;
};

McpSession::McpSession(MainWindow& window, bool attached, Output output)
    : impl_(std::make_unique<Impl>(window, attached, std::move(output))) {}
McpSession::~McpSession() = default;
void McpSession::connect_from_any_thread() { impl_->connect_from_any_thread(); }
bool McpSession::ready() const { return impl_->ready_; }
bool McpSession::closed() const { return impl_->closed_; }
void McpSession::receive_line(const QByteArray& line) { impl_->receive_line(line); }
void McpSession::disconnect_from_any_thread() { impl_->disconnect_from_any_thread(); }
void McpSession::shutdown() { impl_->shutdown(); }
void McpSession::post_event(const QJsonObject& event) { impl_->post_event(event); }
QString McpSession::companion_id() const { return impl_->companion_id_; }
}  // namespace patchy::ui
