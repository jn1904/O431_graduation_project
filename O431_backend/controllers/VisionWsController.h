#pragma once

#include <drogon/WebSocketController.h>

namespace o431 {

/*
 * YOLO 检测结果订阅端（浏览器）：/api/vision/live
 * 消息由 VisionService 通过 LiveHub::vision() 以文本 JSON 广播。
 */
class VisionWsController : public drogon::WebSocketController<VisionWsController> {
  public:
    WS_PATH_LIST_BEGIN
    WS_PATH_ADD("/api/vision/live");
    WS_PATH_LIST_END

    void handleNewConnection(const drogon::HttpRequestPtr &req,
                             const drogon::WebSocketConnectionPtr &conn) override;

    void handleNewMessage(const drogon::WebSocketConnectionPtr &conn,
                          std::string &&message,
                          const drogon::WebSocketMessageType &type) override;

    void handleConnectionClosed(const drogon::WebSocketConnectionPtr &conn) override;
};

}  // namespace o431
