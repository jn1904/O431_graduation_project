#include "ThermalController.h"

#include <drogon/drogon.h>

#include <memory>
#include <string>

#include "DeviceRegistry.h"
#include "ThermalService.h"

using namespace drogon;

namespace o431 {

// GET /api/thermal/latest：返回最新热成像帧
void ThermalController::latest(
    const HttpRequestPtr &req,
    std::function<void(const HttpResponsePtr &)> &&callback)
{
    std::string device = DeviceRegistry::normalize(req->getParameter("device"));
    if (req->getParameter("device").empty()) {
        if (auto registry = globalDeviceRegistry()) {
            device = DeviceRegistry::normalize(registry->lastDeviceId());
        }
    }

    auto registry = globalDeviceRegistry();
    auto ctx = (registry != nullptr) ? registry->find(device) : nullptr;
    auto frame = (ctx && ctx->thermal) ? ctx->thermal->latest() : std::nullopt;
    if (!frame) {
        auto resp = HttpResponse::newNotFoundResponse();
        resp->setBody(R"({"error":"no thermal frame yet"})");
        resp->setContentTypeCode(ContentType::CT_APPLICATION_JSON);
        callback(resp);
        return;
    }

    // 原样返回统一帧格式（带 12 字节头 + 校验和），前端用同一解析器
    auto resp = HttpResponse::newHttpResponse();
    resp->setStatusCode(k200OK);
    resp->setContentTypeCode(ContentType::CT_APPLICATION_OCTET_STREAM);
    resp->addHeader("Cache-Control", "no-store");
    resp->setBody(std::string(frame->data(), frame->size()));
    callback(resp);
}

// GET /api/thermal/status：返回遥测状态（在线、fps、时间戳、环境数据）
void ThermalController::status(
    const HttpRequestPtr &req,
    std::function<void(const HttpResponsePtr &)> &&callback)
{
    std::string device = DeviceRegistry::normalize(req->getParameter("device"));
    if (req->getParameter("device").empty()) {
        if (auto registry = globalDeviceRegistry()) {
            device = DeviceRegistry::normalize(registry->lastDeviceId());
        }
    }

    auto registry = globalDeviceRegistry();
    auto ctx = (registry != nullptr) ? registry->find(device) : nullptr;

    Json::Value json;
    if (ctx && ctx->thermal) {
        json = ctx->thermal->status();
    } else {
        json["device"] = device;
        json["online"] = false;
        json["hasFrame"] = false;
    }

    auto resp = HttpResponse::newHttpJsonResponse(json);
    resp->addHeader("Cache-Control", "no-store");
    callback(resp);
}

}  // namespace o431
