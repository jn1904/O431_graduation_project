#include "VisionController.h"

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

HttpResponsePtr statusResponse()
{
    auto service = globalVisionService();
    if (!service) {
        Json::Value body;
        body["error"] = "vision service not initialized";
        return HttpResponse::newHttpJsonResponse(body);
    }

    auto resp = HttpResponse::newHttpJsonResponse(service->statusJson());
    resp->addHeader("Cache-Control", "no-store");
    return resp;
}

}  // namespace

void VisionController::status(const HttpRequestPtr &req,
                              std::function<void(const HttpResponsePtr &)> &&callback)
{
    (void)req;
    callback(statusResponse());
}

void VisionController::enable(const HttpRequestPtr &req,
                              std::function<void(const HttpResponsePtr &)> &&callback)
{
    auto service = globalVisionService();
    if (!service) {
        sendError(std::move(callback), k503ServiceUnavailable, "vision service 未初始化");
        return;
    }

    auto body = req->getJsonObject();
    if (!body || !(*body)["enabled"].isBool()) {
        sendError(std::move(callback), k400BadRequest, "body 必须是 {\"enabled\": true|false}");
        return;
    }

    service->setEnabled((*body)["enabled"].asBool());
    callback(statusResponse());
}

}  // namespace o431
