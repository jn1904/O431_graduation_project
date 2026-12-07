#include "DeviceController.h"

#include <drogon/drogon.h>

#include <cctype>
#include <string>

#include "DeviceRegistry.h"
#include "MqttSubscriber.h"

using namespace drogon;

namespace o431 {

namespace {

void sendError(std::function<void(const HttpResponsePtr &)> &&callback, HttpStatusCode code,
               const std::string &message)
{
    Json::Value body;
    body["error"] = message;
    auto resp = HttpResponse::newHttpJsonResponse(body);
    resp->setStatusCode(code);
    callback(resp);
}

// 设备 ID = WiFi MAC 后 3 字节的 6 位 hex（见 ESP32 mqtt_uplink.c）
bool validDeviceId(const std::string &id)
{
    if (id.empty() || id.size() > 16) {
        return false;
    }
    for (char c : id) {
        if (!std::isxdigit(static_cast<unsigned char>(c))) {
            return false;
        }
    }
    return true;
}

}  // namespace

// POST /api/device/cmd：构造命令 JSON 经 MQTT 下发到设备
void DeviceController::cmd(const HttpRequestPtr &req,
                           std::function<void(const HttpResponsePtr &)> &&callback)
{
    auto body = req->getJsonObject();
    if (!body) {
        sendError(std::move(callback), k400BadRequest, "body 必须是 JSON");
        return;
    }

    const std::string device = (*body)["device"].asString();
    const std::string cmd = (*body)["cmd"].asString();

    if (!validDeviceId(device)) {
        sendError(std::move(callback), k400BadRequest,
                  "device 不合法：应为设备 ID（MAC 后 3 字节的 hex，如 3f2a1c）");
        return;
    }
    if (cmd.empty()) {
        sendError(std::move(callback), k400BadRequest, "cmd 不能为空");
        return;
    }

    // 除 device/cmd 外的字段原样透传给设备（如 {"cmd":"ping","seq":3}）
    Json::Value payload;
    payload["cmd"] = cmd;
    for (const auto &key : body->getMemberNames()) {
        if (key != "cmd" && key != "device") {
            payload[key] = (*body)[key];
        }
    }

    Json::StreamWriterBuilder writer;
    writer["indentation"] = ""; // 压成一行，MQTT 上更省事
    const std::string json = Json::writeString(writer, payload);

    auto mqtt = globalMqttSubscriber();
    if (mqtt == nullptr || !mqtt->publishCommand(device, json)) {
        sendError(std::move(callback), k503ServiceUnavailable,
                  "MQTT 未连接 broker，指令没有下发");
        return;
    }

    Json::Value ok;
    ok["ok"] = true;
    ok["device"] = device;
    ok["published"] = json;
    callback(HttpResponse::newHttpJsonResponse(ok));
}

// GET /api/device/status：返回 MQTT 连接状态与最近一次 status/ack
void DeviceController::status(const HttpRequestPtr &req,
                              std::function<void(const HttpResponsePtr &)> &&callback)
{
    const std::string device = req->getParameter("device");

    auto mqtt = globalMqttSubscriber();
    Json::Value json;

    if (mqtt != nullptr) {
        json = device.empty() ? mqtt->statusJson() : mqtt->statusForDevice(device);

        if (!device.empty()) {
            // 连接信息是后端到 broker 的全局状态，补进单设备视图
            const Json::Value global = mqtt->statusJson();
            for (const char *key : {"enabled", "connected", "host", "port", "prefix", "video"}) {
                json[key] = global[key];
            }
        }
    }

    auto resp = HttpResponse::newHttpJsonResponse(json);
    resp->addHeader("Cache-Control", "no-store");
    callback(resp);
}

// GET /api/devices：返回设备注册表状态
void DeviceController::devices(const HttpRequestPtr &req,
                               std::function<void(const HttpResponsePtr &)> &&callback)
{
    (void)req;

    auto registry = globalDeviceRegistry();
    Json::Value json = (registry != nullptr) ? registry->statusJson()
                                            : Json::Value(Json::arrayValue);
    auto resp = HttpResponse::newHttpJsonResponse(json);
    resp->addHeader("Cache-Control", "no-store");
    callback(resp);
}

}  // namespace o431
