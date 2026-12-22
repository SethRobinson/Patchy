#pragma once
// Shared by the OpenAI and Gemini Image Tools tests: a local stand-in for the service and an
// in-memory key store, so nothing reaches the network or the system key store.
#include "core/document.hpp"
#include "ui/openai_images.hpp"

#include <QApplication>
#include <QBuffer>
#include <QByteArray>
#include <QElapsedTimer>
#include <QImage>
#include <QImageWriter>
#include <QTcpServer>
#include <QTcpSocket>
#include <QUrl>

#include <chrono>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace patchy::test::image_tools {

template <typename Predicate> bool wait_until(Predicate ready, int timeout_ms = 10000) {
  QElapsedTimer deadline;
  deadline.start();
  while (!ready() && deadline.elapsed() < timeout_ms) {
    QApplication::processEvents(QEventLoop::AllEvents, 10);
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  return ready();
}

inline QByteArray png_of(const QImage& image) {
  QByteArray bytes;
  QBuffer buffer(&bytes);
  buffer.open(QIODevice::WriteOnly);
  QImageWriter writer(&buffer, "png");
  (void)writer.write(image);
  return bytes;
}

// A one-request-per-connection HTTP/1.1 stand-in for an image service. Every request gets
// `status` and `reply_body`, unless `replies` holds one for it (taken from the front).
struct FakeApi {
  struct Request {
    QByteArray method;
    QByteArray path;
    QByteArray headers;
    QByteArray body;
  };
  QTcpServer server;
  std::vector<Request> requests;
  int status{200};
  QByteArray reply_body;
  std::vector<std::pair<int, QByteArray>> replies;

  bool start() {
    if (!server.listen(QHostAddress::LocalHost, 0)) {
      return false;
    }
    QObject::connect(&server, &QTcpServer::newConnection, &server, [this] {
      while (auto* socket = server.nextPendingConnection()) {
        auto buffer = std::make_shared<QByteArray>();
        QObject::connect(socket, &QTcpSocket::readyRead, socket, [this, socket, buffer] {
          buffer->append(socket->readAll());
          const auto header_end = buffer->indexOf("\r\n\r\n");
          if (header_end < 0) {
            return;
          }
          const auto headers = buffer->left(header_end);
          qsizetype length = 0;
          for (const auto& line : headers.split('\n')) {
            if (line.toLower().startsWith("content-length:")) {
              length = line.mid(15).trimmed().toLongLong();
            }
          }
          if (buffer->size() < header_end + 4 + length) {
            return;
          }
          const auto request_line = headers.left(headers.indexOf("\r\n")).split(' ');
          requests.push_back({request_line.value(0), request_line.value(1), headers, buffer->mid(header_end + 4, length)});
          auto reply = std::make_pair(status, reply_body);
          if (!replies.empty()) {
            reply = replies.front();
            replies.erase(replies.begin());
          }
          const QByteArray reason = reply.first == 200 ? "OK" : "Error";
          socket->write("HTTP/1.1 " + QByteArray::number(reply.first) + " " + reason +
                        "\r\nContent-Type: application/json\r\nContent-Length: " + QByteArray::number(reply.second.size()) +
                        "\r\nConnection: close\r\n\r\n" + reply.second);
          socket->disconnectFromHost();
        });
        QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
      }
    });
    return true;
  }
  [[nodiscard]] QUrl base_url() const {
    return QUrl(QStringLiteral("http://127.0.0.1:%1/v1").arg(server.serverPort()));
  }
};

struct MemoryKeyStore final : patchy::ui::openai::KeyStore {
  std::shared_ptr<QString> value;
  explicit MemoryKeyStore(std::shared_ptr<QString> shared) : value(std::move(shared)) {}
  [[nodiscard]] bool available() const override { return true; }
  [[nodiscard]] QString load() const override { return *value; }
  bool save(const QString& key) override {
    *value = key;
    return true;
  }
  bool clear() override {
    value->clear();
    return true;
  }
};

inline const patchy::Layer* find_layer_named(const patchy::Document& document, const std::string& name) {
  for (const auto& layer : document.layers()) {
    if (layer.name() == name) {
      return &layer;
    }
  }
  return nullptr;
}

}  // namespace patchy::test::image_tools
