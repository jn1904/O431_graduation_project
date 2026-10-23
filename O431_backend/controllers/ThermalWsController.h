#pragma once

#include <drogon/WebSocketController.h>

#include <memory>
#include <mutex>
#include <set>
#include <string>

namespace o431 {

/**
 * @brief 遥测 WebSocket 长连接（热成像 + 环境数据）。
 *
 *   /api/telemetry/upload?token=xxx   ESP32 上传二进制帧（统一帧格式）
 *   /api/telemetry/live               浏览器订阅，实时接收每一帧
 *
 * 和视频那条连接（/api/camera/upload）完全独立 —— 这是必须的：
 * TCP 队头阻塞会让一个 4KB 视频帧把遥测堵在后面，反过来也一样。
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

    std::mutex mutex_;
    std::set<std::weak_ptr<drogon::WebSocketConnection>,
             std::owner_less<std::weak_ptr<drogon::WebSocketConnection>>>
        viewers_;
};

}  // namespace o431
