#pragma once

#include <drogon/WebSocketController.h>

#include <string>

namespace o431 {

// 遥测 WebSocket 长连接（热成像+环境数据），订阅者登记在 LiveHub::telemetry()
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
