#include "SettingsController.h"

#include <drogon/drogon.h>

#include <cmath>
#include <memory>
#include <string>

#include "MqttSubscriber.h"
#include "SettingsRepository.h"

using namespace drogon;

namespace o431 {

namespace {

std::shared_ptr<SettingsRepository> settingsRepo()
{
    return std::make_shared<SettingsRepository>(app().getDbClient("default"));
}

// 将 JSON 作为命令经 MQTT 下发到指定设备
bool publishJson(const std::string &device, const Json::Value &json)
{
    auto mqtt = globalMqttSubscriber();
    if (mqtt == nullptr || device.empty()) {
        return false;
    }

    Json::StreamWriterBuilder writer;
    writer["indentation"] = "";
    return mqtt->publishCommand(device, Json::writeString(writer, json));
}

// 限制浮点精度，避免 JSON 里出现 35.799999999999997 这种值
void sendSettingsJson(std::function<void(const HttpResponsePtr &)> &&callback,
                      const Json::Value &settings)
{
    Json::StreamWriterBuilder writer;
    writer["indentation"] = "";
    writer["precision"] = 6;

    auto resp = HttpResponse::newHttpResponse();
    resp->setContentTypeCode(CT_APPLICATION_JSON);
    resp->addHeader("Cache-Control", "no-store");
    resp->setBody(Json::writeString(writer, settings));
    callback(resp);
}

}  // namespace

void SettingsController::sendError(
    std::function<void(const HttpResponsePtr &)> &&callback,
    HttpStatusCode code,
    const std::string &message)
{
    Json::Value body;
    body["error"] = message;
    auto resp = HttpResponse::newHttpJsonResponse(body);
    resp->setStatusCode(code);
    callback(resp);
}

// GET /api/settings
void SettingsController::getSettings(
    const HttpRequestPtr &req,
    std::function<void(const HttpResponsePtr &)> &&callback)
{
    (void)req;
    try {
        sendSettingsJson(std::move(callback), settingsRepo()->load());
    } catch (const std::exception &e) {
        sendError(std::move(callback), k500InternalServerError, e.what());
    }
}

// PUT /api/settings
void SettingsController::updateSettings(
    const HttpRequestPtr &req,
    std::function<void(const HttpResponsePtr &)> &&callback)
{
    auto body = req->getJsonObject();
    if (!body || !body->isObject()) {
        sendError(std::move(callback), k400BadRequest, "body 必须是 JSON 对象");
        return;
    }

    auto repo = settingsRepo();
    Json::Value merged = repo->load();

    const auto readNumber = [&](const char *key, double &out) -> bool {
        if (!body->isMember(key)) {
            return true;
        }
        if (!(*body)[key].isNumeric()) {
            return false;
        }
        out = (*body)[key].asDouble();
        return true;
    };

    double low = merged["bodyTempLowC"].asDouble();
    double high = merged["bodyTempHighC"].asDouble();
    double brightness = merged["brightness"].asDouble();
    double gasWarn = merged["gasWarnPpm"].asDouble();
    double gasAlarm = merged["gasAlarmPpm"].asDouble();

    if (!readNumber("bodyTempLowC", low) || !readNumber("bodyTempHighC", high) ||
        !readNumber("brightness", brightness) || !readNumber("gasWarnPpm", gasWarn) ||
        !readNumber("gasAlarmPpm", gasAlarm)) {
        sendError(std::move(callback), k400BadRequest, "数值字段必须是数字");
        return;
    }

    if (low < 30.0 || high > 45.0 || low >= high) {
        sendError(std::move(callback), k400BadRequest,
                  "体温阈值需满足 30 <= 低 < 高 <= 45");
        return;
    }
    if (brightness < 0.0 || brightness > 100.0) {
        sendError(std::move(callback), k400BadRequest, "brightness 需在 0..100");
        return;
    }
    if (gasWarn <= 0.0 || gasAlarm <= gasWarn || gasAlarm > 20000.0) {
        sendError(std::move(callback), k400BadRequest,
                  "气体阈值需满足 0 < 预警 < 报警 <= 20000");
        return;
    }

    std::string theme = merged["theme"].asString();
    if (body->isMember("theme")) {
        if (!(*body)["theme"].isString()) {
            sendError(std::move(callback), k400BadRequest, "theme 必须是字符串");
            return;
        }
        theme = (*body)["theme"].asString();
        if (theme != "light" && theme != "dark") {
            sendError(std::move(callback), k400BadRequest, "theme 只能是 light/dark");
            return;
        }
    }

    std::string gasInputMode = merged["gasInputMode"].asString();
    if (body->isMember("gasInputMode")) {
        if (!(*body)["gasInputMode"].isString()) {
            sendError(std::move(callback), k400BadRequest, "gasInputMode 必须是字符串");
            return;
        }
        gasInputMode = (*body)["gasInputMode"].asString();
        if (gasInputMode != "ao" && gasInputMode != "do") {
            sendError(std::move(callback), k400BadRequest, "gasInputMode 只能是 ao/do");
            return;
        }
    }

    bool gasDoActiveLow = merged["gasDoActiveLow"].asBool();
    if (body->isMember("gasDoActiveLow")) {
        if (!(*body)["gasDoActiveLow"].isBool()) {
            sendError(std::move(callback), k400BadRequest, "gasDoActiveLow 必须是布尔值");
            return;
        }
        gasDoActiveLow = (*body)["gasDoActiveLow"].asBool();
    }

    merged["bodyTempLowC"] = std::round(low * 10.0) / 10.0;
    merged["bodyTempHighC"] = std::round(high * 10.0) / 10.0;
    merged["brightness"] = static_cast<int>(std::lround(brightness));
    merged["theme"] = theme;
    merged["gasWarnPpm"] = static_cast<int>(std::lround(gasWarn));
    merged["gasAlarmPpm"] = static_cast<int>(std::lround(gasAlarm));
    merged["gasInputMode"] = gasInputMode;
    merged["gasDoActiveLow"] = gasDoActiveLow;

    if (!repo->save(merged)) {
        sendError(std::move(callback), k500InternalServerError, "保存设置失败");
        return;
    }

    // 设置值共享（第一阶段）；下发目标优先请求里的 device，缺省回退最后上报的设备
    std::string device = body->get("device", "").asString();
    if (device.empty() && globalMqttSubscriber() != nullptr) {
        device = globalMqttSubscriber()->lastDeviceId();
    }
    if (device.find('/') != std::string::npos) {
        sendError(std::move(callback), k400BadRequest, "device 不合法");
        return;
    }
    const bool published = publishJson(device, makeApplyCommand(merged));

    Json::Value resp = merged;
    resp["published"] = published;
    resp["device"] = device;
    sendSettingsJson(std::move(callback), resp);
}

// POST /api/device/alarm
void SettingsController::manualAlarm(
    const HttpRequestPtr &req,
    std::function<void(const HttpResponsePtr &)> &&callback)
{
    auto body = req->getJsonObject();
    if (!body || !body->isObject()) {
        sendError(std::move(callback), k400BadRequest, "body 必须是 JSON 对象");
        return;
    }

    const bool on = body->get("on", true).asBool();
    int seconds = body->get("seconds", 10).asInt();
    if (seconds < 1) {
        seconds = 1;
    }
    if (seconds > 600) {
        seconds = 600;
    }

    std::string device = body->get("device", "").asString();
    if (device.empty() && globalMqttSubscriber() != nullptr) {
        device = globalMqttSubscriber()->lastDeviceId();
    }
    if (device.empty()) {
        sendError(std::move(callback), k503ServiceUnavailable,
                  "设备尚未上报过 status，无法确定目标设备");
        return;
    }

    Json::Value cmd;
    cmd["cmd"] = "manual_alarm";
    cmd["on"] = on;
    cmd["seconds"] = seconds;

    if (!publishJson(device, cmd)) {
        sendError(std::move(callback), k503ServiceUnavailable, "MQTT 未连接，指令未下发");
        return;
    }

    Json::Value resp;
    resp["ok"] = true;
    resp["device"] = device;
    resp["command"] = cmd;
    callback(HttpResponse::newHttpJsonResponse(resp));
}

}  // namespace o431
