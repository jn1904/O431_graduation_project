/*
 * 进程内的实时订阅者登记表（视频 / 遥测各一份）。
 *
 * 为什么单独抽出来：WS 控制器实例的生命周期由 drogon 管理，而 MQTT 订阅线程
 * 也要把帧推给浏览器；两边共用这一份登记表，就不依赖控制器的实例语义。
 */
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

    /* 热成像 + 环境数据（/api/telemetry/live） */
    static LiveHub &telemetry();

    /* YOLO 检测结果 JSON（/api/vision/live） */
    static LiveHub &vision();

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
