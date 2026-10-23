#include "CameraController.h"

#include <drogon/drogon.h>

#include <cstdlib>
#include <exception>
#include <filesystem>

#include "CameraService.h"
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

}  // namespace

std::string CameraController::cameraToken()
{
    const char *env = std::getenv("O431_CAM_TOKEN");
    return env != nullptr ? env : "o431-cam-token";
}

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

// POST /api/camera/frame  (raw JPEG body)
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

    auto service = globalCameraService();
    if (service == nullptr) {
        sendError(std::move(callback), k503ServiceUnavailable, "camera service not ready");
        return;
    }

    /*
     * 这个 HTTP 路径同样接受统一帧格式或裸 JPEG（parseFrame 自动识别）。
     * 注意：每帧一次 HTTP 请求响应会被 RTT 拖死，正式链路请用
     * /api/camera/upload 那条 WebSocket；这里留给调试和兼容旧客户端。
     */
    auto parsed = parseFrame(body);
    if (!parsed || parsed->type != FrameType::VideoJpeg) {
        sendError(std::move(callback), k400BadRequest, "bad frame format");
        return;
    }

    service->onFrame(parsed->payload.data(), parsed->payload.size(),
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

    auto service = globalCameraService();
    auto frame = (service != nullptr) ? service->latestFrame() : std::nullopt;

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

    auto service = globalCameraService();
    if (service == nullptr) {
        sendError(std::move(callback), k503ServiceUnavailable, "camera service not ready");
        return;
    }
    callback(HttpResponse::newHttpJsonResponse(service->status()));
}

// POST /api/recordings/start
void CameraController::startRecording(const HttpRequestPtr &req,
                                      std::function<void(const HttpResponsePtr &)> &&callback)
{
    auto service = globalCameraService();
    if (service == nullptr) {
        sendError(std::move(callback), k503ServiceUnavailable, "camera service not ready");
        return;
    }

    const auto body = parseJsonBody(req);
    const auto name = body.get("name", "").asString();

    if (!service->startRecording(name)) {
        sendError(std::move(callback), k409Conflict, "already recording");
        return;
    }

    Json::Value resp;
    resp["recording"] = true;
    resp["status"] = service->status();
    callback(HttpResponse::newHttpJsonResponse(resp));
}

// POST /api/recordings/stop
void CameraController::stopRecording(const HttpRequestPtr &req,
                                     std::function<void(const HttpResponsePtr &)> &&callback)
{
    (void)req;

    auto service = globalCameraService();
    if (service == nullptr) {
        sendError(std::move(callback), k503ServiceUnavailable, "camera service not ready");
        return;
    }

    try {
        auto recording = service->stopRecording();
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

    auto service = globalCameraService();
    try {
        auto rec = recordingRepo()->findById(*id);
        if (!rec.has_value()) {
            sendError(std::move(callback), k404NotFound, "recording not found");
            return;
        }
        recordingRepo()->remove(*id);
        if (service != nullptr) {
            std::error_code ec;
            std::filesystem::remove(service->recordingPath(rec->file), ec);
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

    auto service = globalCameraService();
    if (service == nullptr) {
        sendError(std::move(callback), k503ServiceUnavailable, "camera service not ready");
        return;
    }

    try {
        auto rec = recordingRepo()->findById(*id);
        if (!rec.has_value()) {
            sendError(std::move(callback), k404NotFound, "recording not found");
            return;
        }

        const auto path = service->recordingPath(rec->file);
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
