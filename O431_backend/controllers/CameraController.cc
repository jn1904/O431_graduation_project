#include "CameraController.h"

#include <drogon/drogon.h>

#include <cstdlib>
#include <exception>
#include <filesystem>

#include "CameraService.h"
#include "DeviceRegistry.h"
#include "RecordingRepository.h"
#include "TelemetryFrame.h"

using namespace drogon;

namespace o431 {

namespace {

std::shared_ptr<RecordingRepository> recordingRepo()
{
    return std::make_shared<RecordingRepository>(app().getDbClient("default"));
}

Json::Value parseJsonBody(const HttpRequestPtr &req)
{
    auto json = req->getJsonObject();
    return json ? *json : Json::Value(Json::objectValue);
}

// 取 device 参数，缺省回退到最后上报 status 的设备
std::string deviceOf(const HttpRequestPtr &req)
{
    std::string device = req->getParameter("device");

    if (device.empty()) {
        if (auto registry = globalDeviceRegistry()) {
            device = registry->lastDeviceId();
        }
    }
    return DeviceRegistry::normalize(device);
}

std::shared_ptr<DeviceContext> contextOf(const HttpRequestPtr &req)
{
    auto registry = globalDeviceRegistry();
    return (registry != nullptr) ? registry->find(deviceOf(req)) : nullptr;
}

}  // namespace

std::string CameraController::cameraToken()
{
    const char *env = std::getenv("O431_CAM_TOKEN");
    return env != nullptr ? env : "o431-cam-token";
}

// 从 /api/recordings/{id} 路径解析录像 ID
std::optional<long long> CameraController::parseRecordingId(const std::string &path)
{
    const std::string key = "/api/recordings/";
    const auto pos = path.find(key);
    if (pos == std::string::npos) {
        return std::nullopt;
    }
    auto rest = path.substr(pos + key.size());
    const auto slash = rest.find('/');
    if (slash != std::string::npos) {
        rest = rest.substr(0, slash);
    }
    if (rest.empty()) {
        return std::nullopt;
    }
    try {
        return std::stoll(rest);
    } catch (const std::exception &) {
        return std::nullopt;
    }
}

void CameraController::sendError(std::function<void(const HttpResponsePtr &)> &&callback,
                                 HttpStatusCode code,
                                 const std::string &message)
{
    Json::Value body;
    body["error"] = message;
    auto resp = HttpResponse::newHttpJsonResponse(body);
    resp->setStatusCode(code);
    callback(resp);
}

// POST /api/camera/frame：上传一帧 JPEG（需 token，兼容裸 JPEG/统一帧格式）
void CameraController::uploadFrame(const HttpRequestPtr &req,
                                   std::function<void(const HttpResponsePtr &)> &&callback)
{
    if (req->getHeader("X-Auth-Token") != cameraToken()) {
        sendError(std::move(callback), k401Unauthorized, "invalid camera token");
        return;
    }

    const auto body = req->getBody();
    if (body.empty()) {
        sendError(std::move(callback), k400BadRequest, "empty frame");
        return;
    }

    auto registry = globalDeviceRegistry();
    if (registry == nullptr) {
        sendError(std::move(callback), k503ServiceUnavailable, "camera service not ready");
        return;
    }

    auto parsed = parseFrame(body);
    if (!parsed || parsed->type != FrameType::VideoJpeg) {
        sendError(std::move(callback), k400BadRequest, "bad frame format");
        return;
    }

    auto ctx = registry->getOrCreate(deviceOf(req));
    ctx->camera->onFrame(parsed->payload.data(), parsed->payload.size(),
                         parsed->session, parsed->timestampMs);

    Json::Value ok;
    ok["ok"] = true;
    ok["size"] = static_cast<Json::Int64>(parsed->payload.size());
    ok["timestampMs"] = static_cast<Json::UInt>(parsed->timestampMs);
    callback(HttpResponse::newHttpJsonResponse(ok));
}

// GET /api/camera/latest
void CameraController::latestFrame(const HttpRequestPtr &req,
                                   std::function<void(const HttpResponsePtr &)> &&callback)
{
    (void)req;

    auto ctx = contextOf(req);
    auto frame = (ctx && ctx->camera) ? ctx->camera->latestFrame() : std::nullopt;

    if (!frame.has_value()) {
        auto resp = HttpResponse::newHttpResponse();
        resp->setStatusCode(k204NoContent);
        callback(resp);
        return;
    }

    auto resp = HttpResponse::newHttpResponse();
    resp->setStatusCode(k200OK);
    resp->setContentTypeString("image/jpeg");
    resp->addHeader("Cache-Control", "no-store");
    resp->setBody(std::string(frame->begin(), frame->end()));
    callback(resp);
}

// GET /api/camera/status
void CameraController::status(const HttpRequestPtr &req,
                              std::function<void(const HttpResponsePtr &)> &&callback)
{
    (void)req;

    auto ctx = contextOf(req);
    if (ctx && ctx->camera) {
        callback(HttpResponse::newHttpJsonResponse(ctx->camera->status()));
        return;
    }

    Json::Value json;
    json["device"] = deviceOf(req);
    json["online"] = false;
    json["recording"] = false;
    json["fps"] = 0.0;
    callback(HttpResponse::newHttpJsonResponse(json));
}

// POST /api/recordings/start
void CameraController::startRecording(const HttpRequestPtr &req,
                                      std::function<void(const HttpResponsePtr &)> &&callback)
{
    auto ctx = contextOf(req);
    if (!ctx || !ctx->camera) {
        sendError(std::move(callback), k404NotFound, "device not found");
        return;
    }

    const auto body = parseJsonBody(req);
    const auto name = body.get("name", "").asString();

    if (!ctx->camera->startRecording(name)) {
        sendError(std::move(callback), k409Conflict, "already recording");
        return;
    }

    Json::Value resp;
    resp["recording"] = true;
    resp["device"] = ctx->id;
    resp["status"] = ctx->camera->status();
    callback(HttpResponse::newHttpJsonResponse(resp));
}

// POST /api/recordings/stop
void CameraController::stopRecording(const HttpRequestPtr &req,
                                     std::function<void(const HttpResponsePtr &)> &&callback)
{
    (void)req;

    auto ctx = contextOf(req);
    if (!ctx || !ctx->camera) {
        sendError(std::move(callback), k404NotFound, "device not found");
        return;
    }

    try {
        auto recording = ctx->camera->stopRecording();
        if (!recording.has_value()) {
            sendError(std::move(callback), k409Conflict, "not recording");
            return;
        }
        callback(HttpResponse::newHttpJsonResponse(recording->toJson()));
    } catch (const std::exception &e) {
        sendError(std::move(callback), k500InternalServerError, e.what());
    }
}

// GET /api/recordings
void CameraController::listRecordings(const HttpRequestPtr &req,
                                      std::function<void(const HttpResponsePtr &)> &&callback)
{
    (void)req;
    try {
        Json::Value array(Json::arrayValue);
        for (const auto &rec : recordingRepo()->list()) {
            array.append(rec.toJson());
        }
        callback(HttpResponse::newHttpJsonResponse(array));
    } catch (const std::exception &e) {
        sendError(std::move(callback), k500InternalServerError, e.what());
    }
}

// GET /api/recordings/{id}
void CameraController::getRecording(const HttpRequestPtr &req,
                                    std::function<void(const HttpResponsePtr &)> &&callback)
{
    auto id = parseRecordingId(req->path());
    if (!id.has_value()) {
        sendError(std::move(callback), k400BadRequest, "invalid id");
        return;
    }
    try {
        auto rec = recordingRepo()->findById(*id);
        if (!rec.has_value()) {
            sendError(std::move(callback), k404NotFound, "recording not found");
            return;
        }
        callback(HttpResponse::newHttpJsonResponse(rec->toJson()));
    } catch (const std::exception &e) {
        sendError(std::move(callback), k500InternalServerError, e.what());
    }
}

// DELETE /api/recordings/{id}
void CameraController::deleteRecording(const HttpRequestPtr &req,
                                       std::function<void(const HttpResponsePtr &)> &&callback)
{
    auto id = parseRecordingId(req->path());
    if (!id.has_value()) {
        sendError(std::move(callback), k400BadRequest, "invalid id");
        return;
    }

    auto registry = globalDeviceRegistry();
    try {
        auto rec = recordingRepo()->findById(*id);
        if (!rec.has_value()) {
            sendError(std::move(callback), k404NotFound, "recording not found");
            return;
        }
        recordingRepo()->remove(*id);
        if (registry != nullptr) {
            std::error_code ec;
            std::filesystem::remove(registry->recordingPath(rec->file), ec);
        }

        Json::Value resp;
        resp["deleted"] = true;
        resp["id"] = static_cast<Json::Int64>(*id);
        callback(HttpResponse::newHttpJsonResponse(resp));
    } catch (const std::exception &e) {
        sendError(std::move(callback), k500InternalServerError, e.what());
    }
}

// GET /api/recordings/{id}/video
void CameraController::video(const HttpRequestPtr &req,
                             std::function<void(const HttpResponsePtr &)> &&callback)
{
    auto id = parseRecordingId(req->path());
    if (!id.has_value()) {
        sendError(std::move(callback), k400BadRequest, "invalid id");
        return;
    }

    auto registry = globalDeviceRegistry();
    if (registry == nullptr) {
        sendError(std::move(callback), k503ServiceUnavailable, "camera service not ready");
        return;
    }

    try {
        auto rec = recordingRepo()->findById(*id);
        if (!rec.has_value()) {
            sendError(std::move(callback), k404NotFound, "recording not found");
            return;
        }

        const auto path = registry->recordingPath(rec->file);
        if (!std::filesystem::exists(path)) {
            sendError(std::move(callback), k404NotFound, "recording file missing");
            return;
        }

        // 传入 req 后 Drogon 会自动处理 Range 请求（<video> 拖动进度条要用）
        const std::string typeString =
            (path.extension() == ".mp4") ? "video/mp4" : "video/x-motion-jpeg";
        callback(HttpResponse::newFileResponse(
            path.string(), "", CT_NONE, typeString, req));
    } catch (const std::exception &e) {
        sendError(std::move(callback), k500InternalServerError, e.what());
    }
}

}  // namespace o431
