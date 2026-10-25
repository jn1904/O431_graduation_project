#pragma once

#include <drogon/WebSocketController.h>

#include <string>

namespace o431 {

/**
 * @brief 遥测 WebSocket 长连接（热成像 + 环境数据）。
 *
 *   /api/telemetry/upload?token=xxx   ESP32 上传二进制帧（统一帧格式）
 *   /api/telemetry/live               浏览器订阅，实时接收每一帧
 *
 * 订阅者登记在 LiveHub::telemetry() 里 —— MQTT 订阅线程也往同一个 Hub 广播，
 * 所以设备走 WebSocket 还是走 MQTT，浏览器端完全透明。
 *
 * 帧格式见 models/TelemetryFrame.h。
 */
class ThermalWsController : public drogon::WebSocketController<ThermalWsController> {
  public:
    WS_PATH_LIST_BEGIN
    WS_PATH_ADD("/api/telemetry/upload");
    WS_PATH_ADD("/api/telemetry/live");
    WS_PATH_LIST_END

    void handleNewMessage(const drogon::WebSocketConnectionPtr &conn,
                          std::string &&message,
                          const drogon::WebSocketMessageType &type) override;

    void handleNewConnection(const drogon::HttpRequestPtr &req,
                             const drogon::WebSocketConnectionPtr &conn) override;

    void handleConnectionClosed(const drogon::WebSocketConnectionPtr &conn) override;

  private:
    static std::string deviceToken();
};

}  // namespace o431
