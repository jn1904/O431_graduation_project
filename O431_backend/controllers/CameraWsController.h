#pragma once

#include <drogon/WebSocketController.h>

#include <memory>
#include <mutex>
#include <set>
#include <string>

namespace o431 {

/**
 * 摄像头 WebSocket 长连接：
 *   /api/camera/upload?token=xxx  — ESP32 上传二进制 JPEG 帧（发完不等回包）
 *   /api/camera/live              — 浏览器订阅，实时接收每一帧
 *
 * 相比每帧一次 HTTP 请求-响应，长连接把"每帧一个 RTT"消掉了，
 * 帧率不再被网络延迟限制。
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

    std::mutex mutex_;
    std::set<std::weak_ptr<drogon::WebSocketConnection>,
             std::owner_less<std::weak_ptr<drogon::WebSocketConnection>>>
        viewers_;
};

}  // namespace o431
