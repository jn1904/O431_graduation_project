#include "MqttSubscriber.h"

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <string_view>

#ifdef O431_HAVE_MQTT
#include <mosquitto.h>
#endif

#include <drogon/drogon.h>

#include "CameraService.h"
#include "DeviceRegistry.h"
#include "LiveHub.h"
#include "SettingsRepository.h"
#include "TelemetryFrame.h"
#include "ThermalService.h"
#include "VisionService.h"

namespace o431 {

#ifdef O431_HAVE_MQTT

namespace {

long long nowWallMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

std::string envString(const char *name, const char *fallback)
{
    const char *v = std::getenv(name);
    return (v != nullptr && *v != '\0') ? std::string(v) : std::string(fallback);
}

int envInt(const char *name, int fallback)
{
    const char *v = std::getenv(name);
    if (v == nullptr || *v == '\0') {
        return fallback;
    }
    return std::atoi(v);
}

bool envFlag(const char *name)
{
    const char *v = std::getenv(name);
    return v != nullptr && std::atoi(v) != 0;
}

}  // namespace

MqttSubscriber::~MqttSubscriber()
{
    stop();
}

bool MqttSubscriber::start()
{
    host_ = envString("O431_MQTT_HOST", "127.0.0.1");
    port_ = envInt("O431_MQTT_PORT", 1884);
    prefix_ = envString("O431_MQTT_PREFIX", "o431");
    wantVideo_ = envFlag("O431_MQTT_VIDEO");

    const std::string user = envString("O431_MQTT_USER", "");
    const std::string pass = envString("O431_MQTT_PASS", "");
    const std::string clientId = envString("O431_MQTT_CLIENT_ID", "o431-backend");

    mosquitto_lib_init();
    mosq_ = mosquitto_new(clientId.c_str(), true, this);
    if (mosq_ == nullptr) {
        LOG_ERROR << "MQTT: mosquitto_new 失败";
        mosquitto_lib_cleanup();
        return false;
    }

    mosquitto_connect_callback_set(mosq_, onConnectCb);
    mosquitto_message_callback_set(mosq_, onMessageCb);
    mosquitto_disconnect_callback_set(mosq_, onDisconnectCb);
    if (!user.empty()) {
        mosquitto_username_pw_set(mosq_, user.c_str(), pass.empty() ? nullptr : pass.c_str());
    }

    thread_ = std::thread([this]() { reconnectLoop(); });

    LOG_INFO << "MQTT: 订阅 " << prefix_ << "/+/thermal,env,status"
             << (wantVideo_ ? ",video" : "") << " @ " << host_ << ":" << port_;

    return true;
}

void MqttSubscriber::stop()
{
    quitting_.store(true);
    if (mosq_ != nullptr) {
        mosquitto_disconnect(mosq_);
    }
    if (thread_.joinable()) {
        thread_.join();
    }
    if (mosq_ != nullptr) {
        mosquitto_destroy(mosq_);
        mosq_ = nullptr;
    }
    mosquitto_lib_cleanup();
}

void MqttSubscriber::subscribeAll()
{
    const std::string base = prefix_ + "/+/";

    struct Topic {
        const char *name;
        int qos;
    };

    const Topic topics[] = {
        {"thermal", 0},
        {"env", 1},
        {"status", 1},
        {"ack", 1},
    };

    for (const auto &t : topics) {
        const std::string full = base + t.name;
        (void)mosquitto_subscribe(mosq_, nullptr, full.c_str(), t.qos);
    }

    if (wantVideo_) {
        const std::string full = base + "video";
        (void)mosquitto_subscribe(mosq_, nullptr, full.c_str(), 0);
    }
}

void MqttSubscriber::reconnectLoop()
{
    int backoffMs = 1000;

    while (!quitting_.load()) {
        const int rc = mosquitto_connect(mosq_, host_.c_str(), port_, 10);

        if (rc == MOSQ_ERR_SUCCESS) {
            backoffMs = 1000;
            connected_.store(true);
            /* 阻塞到连接断开（或 stop() 里 disconnect） */
            mosquitto_loop_forever(mosq_, -1, 1);
            connected_.store(false);
            if (quitting_.load()) {
                break;
            }
            LOG_WARN << "MQTT: 连接断开，准备重连";
        } else {
            LOG_WARN << "MQTT: 连接 " << host_ << ":" << port_
                     << " 失败（" << mosquitto_strerror(rc) << "），" << backoffMs
                     << " ms 后重试";
        }

        /* 退避，同时保证 stop() 能及时退出 */
        int slept = 0;
        while (slept < backoffMs && !quitting_.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            slept += 50;
        }
        backoffMs = std::min(backoffMs * 2, 15000);
    }
}

void MqttSubscriber::onConnectCb(struct mosquitto *m, void *obj, int rc)
{
    (void)m;
    auto *self = static_cast<MqttSubscriber *>(obj);

    if (self == nullptr) {
        return;
    }
    if (rc != 0) {
        LOG_WARN << "MQTT: 连接被拒绝（" << mosquitto_strerror(rc) << "）";
        return;
    }
    self->connected_.store(true);
    self->subscribeAll();
    LOG_INFO << "MQTT: 已连接 " << self->host_ << ":" << self->port_;
}

void MqttSubscriber::onDisconnectCb(struct mosquitto *m, void *obj, int rc)
{
    (void)m;
    auto *self = static_cast<MqttSubscriber *>(obj);

    if (self != nullptr) {
        self->connected_.store(false);
    }
    LOG_WARN << "MQTT: 连接断开（rc=" << rc << "）";
}

void MqttSubscriber::onMessageCb(struct mosquitto *m, void *obj,
                                const struct mosquitto_message *msg)
{
    (void)m;
    auto *self = static_cast<MqttSubscriber *>(obj);

    if (self == nullptr || msg == nullptr || msg->payload == nullptr) {
        return;
    }

    /* 主题形如 <prefix>/<device>/<kind> */
    const std::string topic = (msg->topic != nullptr) ? msg->topic : "";
    const auto slash = topic.rfind('/');
    const std::string kind = (slash == std::string::npos) ? topic : topic.substr(slash + 1);

    std::string device;
    if (slash != std::string::npos && slash > 0) {
        const auto prev = topic.rfind('/', slash - 1);
        if (prev != std::string::npos) {
            device = topic.substr(prev + 1, slash - prev - 1);
        }
    }

    self->handleMessage(kind, device, static_cast<const char *>(msg->payload),
                        static_cast<std::size_t>(msg->payloadlen));
}

void MqttSubscriber::handleMessage(const std::string &kind, const std::string &device,
                                  const char *payload, std::size_t len)
{
    /* 状态 / 回执是纯 JSON 文本，不套统一帧 */
    if (kind == "status" || kind == "ack") {
        const std::string text(payload, len);

        {
            std::lock_guard<std::mutex> lock(state_mutex_);
            if (kind == "status") {
                lastStatus_ = text;
                if (!device.empty()) {
                    lastStatusDevice_ = device;
                    deviceStatus_[device] = text;
                    deviceSeenMs_[device] = nowWallMs();
                }
            } else {
                lastAck_ = text;
                if (!device.empty()) {
                    lastAckDevice_ = device;
                    deviceAck_[device] = text;
                    deviceSeenMs_[device] = nowWallMs();
                }
            }
        }

        if (!device.empty()) {
            if (auto registry = globalDeviceRegistry()) {
                (void)registry->getOrCreate(device);
            }
        }

        LOG_INFO << "MQTT " << kind << ": " << text;

        // 设备上线时把后端已保存的设置补发一次（ESP32 刚启动时没有设置）。
        const bool online = text.find("\"online\":true") != std::string::npos ||
                            text.find("\"online\": true") != std::string::npos;
        if (kind == "status" && online && !device.empty()) {
            if (auto repo = globalSettingsRepository()) {
                Json::StreamWriterBuilder writer;
                writer["indentation"] = "";
                const std::string json =
                    Json::writeString(writer, makeApplyCommand(repo->load()));
                (void)publishCommand(device, json);
            }
        }
        return;
    }

    const std::string_view view(payload, len);
    const auto parsed = parseFrame(view);

    if (!parsed) {
        LOG_WARN << "MQTT " << kind << ": 帧不合法（" << len << " 字节）";
        return;
    }

    if (kind == "thermal") {
        if (parsed->type != FrameType::Thermal) {
            LOG_WARN << "MQTT thermal: 类型不对（" << static_cast<int>(parsed->type) << "）";
            return;
        }
        if (auto registry = globalDeviceRegistry()) {
            auto ctx = registry->getOrCreate(device);
            if (ctx && ctx->thermal) {
                ctx->thermal->onThermal(parsed->payload.data(), parsed->payload.size(),
                                        parsed->session, parsed->timestampMs);
            }
        }
        /* 原样转给浏览器（保留头部里的 session / 时间戳） */
        LiveHub::telemetry(device).broadcast(payload, len);
    } else if (kind == "env") {
        if (parsed->type != FrameType::Env) {
            LOG_WARN << "MQTT env: 类型不对";
            return;
        }
        if (auto registry = globalDeviceRegistry()) {
            auto ctx = registry->getOrCreate(device);
            if (ctx && ctx->thermal) {
                ctx->thermal->onEnv(parsed->payload, parsed->session, parsed->timestampMs);
            }
        }
        LiveHub::telemetry(device).broadcast(payload, len);
    } else if (kind == "video") {
        if (parsed->type != FrameType::VideoJpeg) {
            LOG_WARN << "MQTT video: 类型不对";
            return;
        }
        if (auto registry = globalDeviceRegistry()) {
            auto ctx = registry->getOrCreate(device);
            if (ctx && ctx->camera) {
                ctx->camera->onFrame(parsed->payload.data(), parsed->payload.size(),
                                     parsed->session, parsed->timestampMs);
            }
            if (ctx && ctx->vision) {
                ctx->vision->submitFrame(parsed->payload.data(), parsed->payload.size());
            }
        }
        LiveHub::camera(device).broadcast(payload, len);
    }
}

bool MqttSubscriber::publishCommand(const std::string &device, const std::string &json)
{
    if (mosq_ == nullptr || !connected_.load()) {
        LOG_WARN << "MQTT: 未连接 broker，指令没发出去";
        return false;
    }
    if (device.empty() || device.find('/') != std::string::npos) {
        LOG_WARN << "MQTT: 设备 ID 不合法: " << device;
        return false;
    }

    const std::string topic = prefix_ + "/" + device + "/cmd";
    const int mid = mosquitto_publish(mosq_, nullptr, topic.c_str(), (int)json.size(), json.data(),
                                     1, 0);

    if (mid < 0) {
        LOG_WARN << "MQTT: 发布指令失败: " << mosquitto_strerror(mid);
        return false;
    }
    LOG_INFO << "MQTT: 指令已下发 " << topic << " -> " << json;
    return true;
}

std::string MqttSubscriber::lastDeviceId() const
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    return lastStatusDevice_;
}

Json::Value MqttSubscriber::statusForDevice(const std::string &device) const
{
    std::lock_guard<std::mutex> lock(state_mutex_);

    Json::Value json;
    json["device"] = device;

    auto st = deviceStatus_.find(device);
    if (st != deviceStatus_.end()) {
        json["lastStatus"] = st->second;
    }

    auto ack = deviceAck_.find(device);
    if (ack != deviceAck_.end()) {
        json["lastAck"] = ack->second;
    }

    auto seen = deviceSeenMs_.find(device);
    if (seen != deviceSeenMs_.end()) {
        json["lastSeenAt"] = static_cast<Json::Int64>(seen->second);
        json["lastSeenAgoMs"] =
            static_cast<Json::Int64>(nowWallMs() - seen->second);
    }

    return json;
}

Json::Value MqttSubscriber::statusJson() const
{
    Json::Value json;

    json["enabled"] = true;
    json["connected"] = connected_.load();
    json["host"] = host_;
    json["port"] = port_;
    json["prefix"] = prefix_;
    json["video"] = wantVideo_;

    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        json["lastStatus"] = lastStatus_;
        json["lastAck"] = lastAck_;
        json["lastDevice"] = lastStatusDevice_;
    }
    return json;
}

#else /* !O431_HAVE_MQTT */

MqttSubscriber::~MqttSubscriber() = default;

bool MqttSubscriber::start()
{
    LOG_WARN << "MQTT 支持未编译（缺少 libmosquitto-dev），遥测只能走 WebSocket";
    return false;
}

void MqttSubscriber::stop()
{
}

bool MqttSubscriber::publishCommand(const std::string &device, const std::string &json)
{
    (void)device;
    (void)json;
    return false;
}

std::string MqttSubscriber::lastDeviceId() const
{
    return {};
}

Json::Value MqttSubscriber::statusForDevice(const std::string &device) const
{
    Json::Value json;
    json["device"] = device;
    json["enabled"] = false;
    json["reason"] = "libmosquitto not available at build time";
    return json;
}

Json::Value MqttSubscriber::statusJson() const
{
    Json::Value json;

    json["enabled"] = false;
    json["reason"] = "libmosquitto not available at build time";
    return json;
}

#endif /* O431_HAVE_MQTT */

}  // namespace o431
