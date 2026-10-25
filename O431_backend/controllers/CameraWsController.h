#pragma once

#include <drogon/WebSocketController.h>

#include <string>

namespace o431 {

/**
 * 摄像头 WebSocket 长连接：
 *   /api/camera/upload?token=xxx  — ESP32 上传二进制 JPEG 帧（发完不等回包）
 *   /api/camera/live              — 浏览器订阅，实时接收每一帧
 *
 * 订阅者登记在 LiveHub::camera() 里（MQTT 的 video 主题也往这里广播）。
 */
class CameraWsController : public drogon::WebSocketController<CameraWsController> {
  public:
    WS_PATH_LIST_BEGIN
    WS_PATH_ADD("/api/camera/upload");
    WS_PATH_ADD("/api/camera/live");
    WS_PATH_LIST_END

    void handleNewMessage(const drogon::WebSocketConnectionPtr &conn,
                          std::string &&message,
                          const drogon::WebSocketMessageType &type) override;

    void handleNewConnection(const drogon::HttpRequestPtr &req,
                             const drogon::WebSocketConnectionPtr &conn) override;

    void handleConnectionClosed(const drogon::WebSocketConnectionPtr &conn) override;

  private:
    static std::string cameraToken();
};

}  // namespace o431
