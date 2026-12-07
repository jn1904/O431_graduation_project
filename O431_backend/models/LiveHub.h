// 进程内的实时订阅者登记表（视频/遥测/视觉各一份），供 WS 控制器与 MQTT 线程共用。
#pragma once

#include <drogon/WebSocketConnection.h>

#include <cstddef>
#include <memory>
#include <mutex>
#include <set>
#include <string>

namespace o431 {

class LiveHub {
  public:
    /* 摄像头实时帧（/api/camera/live） */
    static LiveHub &camera();
    static LiveHub &camera(const std::string &device);

    /* 热成像 + 环境数据（/api/telemetry/live） */
    static LiveHub &telemetry();
    static LiveHub &telemetry(const std::string &device);

    /* YOLO 检测结果 JSON（/api/vision/live） */
    static LiveHub &vision();
    static LiveHub &vision(const std::string &device);

    void add(const drogon::WebSocketConnectionPtr &conn);
    void remove(const drogon::WebSocketConnectionPtr &conn);
    std::size_t size() const;

    /* 把一帧二进制数据发给所有订阅者（已断开的顺手清掉） */
    void broadcast(const char *data, std::size_t len);

    /* 文本消息（JSON）广播 */
    void broadcastText(const std::string &text);

  private:
    LiveHub() = default;

    void broadcastMsg(const char *data, std::size_t len,
                      drogon::WebSocketMessageType type);

    mutable std::mutex mutex_;
    std::set<std::weak_ptr<drogon::WebSocketConnection>,
             std::owner_less<std::weak_ptr<drogon::WebSocketConnection>>>
        viewers_;
};

}  // namespace o431
