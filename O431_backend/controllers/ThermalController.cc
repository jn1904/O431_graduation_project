#include "ThermalController.h"

#include <drogon/drogon.h>

#include <memory>

#include "ThermalService.h"

using namespace drogon;

namespace o431 {

void ThermalController::latest(
    const HttpRequestPtr &req,
    std::function<void(const HttpResponsePtr &)> &&callback)
{
    (void)req;

    auto service = globalThermalService();
    auto frame = (service != nullptr) ? service->latest() : std::nullopt;
    if (!frame) {
        auto resp = HttpResponse::newNotFoundResponse();
        resp->setBody(R"({"error":"no thermal frame yet"})");
        resp->setContentTypeCode(ContentType::CT_APPLICATION_JSON);
        callback(resp);
        return;
    }

    /* 原样返回统一帧格式（带 12 字节头 + 校验和），前端用同一个解析器 */
    auto resp = HttpResponse::newHttpResponse();
    resp->setStatusCode(k200OK);
    resp->setContentTypeCode(ContentType::CT_APPLICATION_OCTET_STREAM);
    resp->addHeader("Cache-Control", "no-store");
    resp->setBody(std::string(frame->data(), frame->size()));
    callback(resp);
}

void ThermalController::status(
    const HttpRequestPtr &req,
    std::function<void(const HttpResponsePtr &)> &&callback)
{
    (void)req;

    auto service = globalThermalService();
    Json::Value json = (service != nullptr) ? service->status() : Json::Value(Json::objectValue);

    auto resp = HttpResponse::newHttpJsonResponse(json);
    resp->addHeader("Cache-Control", "no-store");
    callback(resp);
}

}  // namespace o431
