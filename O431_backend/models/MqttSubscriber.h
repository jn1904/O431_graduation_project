// MQTT 遥测订阅（libmosquitto）：解析统一帧后喂给 Thermal/Camera 服务并经 LiveHub 转发给浏览器。
#pragma once

#include <json/json.h>

#include <atomic>
#include <cstddef>
#include <map>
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

    /* 最近一次上报 status 的设备 ID（空 = 还没有设备上报过） */
    std::string lastDeviceId() const;

    /* 指定设备的 MQTT 状态 / 回执 / 最近上报时间 */
    Json::Value statusForDevice(const std::string &device) const;

    /* 运行状态（连接情况 + 最近一次 status / ack） */
    Json::Value statusJson() const;

  private:
    static void onConnectCb(struct mosquitto *m, void *obj, int rc);
    static void onMessageCb(struct mosquitto *m, void *obj, const struct mosquitto_message *msg);
    static void onDisconnectCb(struct mosquitto *m, void *obj, int rc);

    void subscribeAll();
    void handleMessage(const std::string &kind, const std::string &device,
                       const char *payload, std::size_t len);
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

    std::map<std::string, std::string> deviceStatus_;
    std::map<std::string, std::string> deviceAck_;
    std::map<std::string, long long> deviceSeenMs_;
};

/* 全局单例（main.cc 里创建） */
inline std::shared_ptr<MqttSubscriber> &globalMqttSubscriber()
{
    static std::shared_ptr<MqttSubscriber> instance;
    return instance;
}

}  // namespace o431
