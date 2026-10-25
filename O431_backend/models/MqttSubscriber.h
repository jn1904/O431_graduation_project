/*
 * MQTT 遥测订阅（libmosquitto）。
 *
 * 设备侧（ESP32-CAM）按设计文档把热成像 / 环境数据发布到 broker：
 *   <prefix>/<device>/thermal   负载 = 统一帧（0x02，1549 B）
 *   <prefix>/<device>/env       负载 = 统一帧（0x03，25 B）
 *   <prefix>/<device>/status    负载 = JSON 状态（LWT 掉线检测用）
 *   <prefix>/<device>/video     负载 = 统一帧（0x01，JPEG；默认不订阅）
 *
 * 订阅后：解析统一帧 -> 喂给 ThermalService / CameraService -> 经 LiveHub
 * 转发给浏览器（前端仍用原来的 /api/telemetry/live、/api/camera/live）。
 *
 * 环境变量（都有默认值）：
 *   O431_MQTT_HOST       默认 127.0.0.1
 *   O431_MQTT_PORT       默认 1884
 *   O431_MQTT_USER       默认空（匿名）
 *   O431_MQTT_PASS       默认空
 *   O431_MQTT_PREFIX     默认 o431
 *   O431_MQTT_VIDEO      默认 0（置 1 时也订阅 <prefix>/+/video）
 *   O431_MQTT_CLIENT_ID  默认 o431-backend
 */
#pragma once

#include <json/json.h>

#include <atomic>
#include <cstddef>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

struct mosquitto;
struct mosquitto_message;

namespace o431 {

class MqttSubscriber {
  public:
    MqttSubscriber() = default;
    ~MqttSubscriber();

    MqttSubscriber(const MqttSubscriber &) = delete;
    MqttSubscriber &operator=(const MqttSubscriber &) = delete;

    /* 连接 broker 并在后台线程跑事件循环；连不上只打日志、不阻塞 HTTP/WS */
    bool start();
    void stop();

    /* 向设备下发指令：<prefix>/<device>/cmd（body 是 JSON，如 {"cmd":"reboot"}） */
    bool publishCommand(const std::string &device, const std::string &json);

    /* 运行状态（连接情况 + 最近一次 status / ack） */
    Json::Value statusJson() const;

  private:
    static void onConnectCb(struct mosquitto *m, void *obj, int rc);
    static void onMessageCb(struct mosquitto *m, void *obj, const struct mosquitto_message *msg);
    static void onDisconnectCb(struct mosquitto *m, void *obj, int rc);

    void subscribeAll();
    void handleMessage(const std::string &kind, const char *payload, std::size_t len);
    void reconnectLoop();

    struct mosquitto *mosq_ = nullptr;
    std::thread thread_;
    std::atomic<bool> quitting_{false};
    std::atomic<bool> connected_{false};

    std::string host_ = "127.0.0.1";
    int port_ = 1884;
    std::string prefix_ = "o431";
    bool wantVideo_ = false;

    /* 最近收到的设备状态 / 指令回执（给 /api/device/status 用） */
    mutable std::mutex state_mutex_;
    std::string lastStatusDevice_;
    std::string lastStatus_;
    std::string lastAckDevice_;
    std::string lastAck_;
};

/* 全局单例（main.cc 里创建） */
inline std::shared_ptr<MqttSubscriber> &globalMqttSubscriber()
{
    static std::shared_ptr<MqttSubscriber> instance;
    return instance;
}

}  // namespace o431
