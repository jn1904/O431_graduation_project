#include "VisionController.h"

#include <string>

#include "DeviceRegistry.h"
#include "VisionService.h"

using namespace drogon;

namespace o431 {

namespace {

void sendError(std::function<void(const HttpResponsePtr &)> &&callback,
               HttpStatusCode code, const std::string &message)
{
    Json::Value body;
    body["error"] = message;
    auto resp = HttpResponse::newHttpJsonResponse(body);
    resp->setStatusCode(code);
    callback(resp);
}

// 取目标设备：body > 查询参数 > 最后上报 status 的设备
std::string deviceOf(const HttpRequestPtr &req, const Json::Value *body = nullptr)
{
    std::string device;

    if (body != nullptr && body->isMember("device") && (*body)["device"].isString()) {
        device = (*body)["device"].asString();
    }
    if (device.empty()) {
        device = req->getParameter("device");
    }
    if (device.empty()) {
        if (auto registry = globalDeviceRegistry()) {
            device = registry->lastDeviceId();
        }
    }
    return DeviceRegistry::normalize(device);
}

// 组装设备的 YOLO 检测状态 JSON
HttpResponsePtr statusResponse(const std::string &device)
{
    auto registry = globalDeviceRegistry();
    auto ctx = (registry != nullptr) ? registry->find(device) : nullptr;

    Json::Value json;
    if (ctx && ctx->vision) {
        json = ctx->vision->statusJson();
    } else {
        json["device"] = device;
        json["enabled"] = false;
        json["requests"] = 0;
        json["errors"] = 0;
        json["lastMs"] = 0.0;
        json["alarm"] = false;
        json["detections"] = Json::Value(Json::arrayValue);
        json["lastResultAgeMs"] = -1;
        json["error"] = "device not found";
    }

    auto resp = HttpResponse::newHttpJsonResponse(json);
    resp->addHeader("Cache-Control", "no-store");
    return resp;
}

}  // namespace

// GET /api/vision/status：返回 YOLO 检测状态
void VisionController::status(const HttpRequestPtr &req,
                              std::function<void(const HttpResponsePtr &)> &&callback)
{
    callback(statusResponse(deviceOf(req)));
}

// POST /api/vision/enable：开关 YOLO 检测（body: {"enabled": true|false}）
void VisionController::enable(const HttpRequestPtr &req,
                              std::function<void(const HttpResponsePtr &)> &&callback)
{
    auto body = req->getJsonObject();
    if (!body || !(*body)["enabled"].isBool()) {
        sendError(std::move(callback), k400BadRequest, "body 必须是 {\"enabled\": true|false}");
        return;
    }

    const std::string device = deviceOf(req, body.get());

    auto registry = globalDeviceRegistry();
    auto ctx = (registry != nullptr) ? registry->find(device) : nullptr;
    if (!ctx || !ctx->vision) {
        sendError(std::move(callback), k404NotFound, "device not found");
        return;
    }

    ctx->vision->setEnabled((*body)["enabled"].asBool());
    callback(statusResponse(device));
}

}  // namespace o431
