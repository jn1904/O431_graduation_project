#include "StorageController.h"

#include <drogon/drogon.h>

#include <algorithm>
#include <filesystem>
#include <memory>
#include <system_error>

#include "EventRepository.h"
#include "RetentionService.h"

using namespace drogon;

namespace o431 {

namespace {

std::shared_ptr<EventRepository> eventRepo()
{
    return std::make_shared<EventRepository>(app().getDbClient("default"));
}

}  // namespace

// 从 /api/events/{id} 路径解析事件 ID
std::optional<long long> StorageController::parseEventId(const std::string &path)
{
    const std::string key = "/api/events/";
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

void StorageController::sendError(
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

// GET /api/storage/status
void StorageController::storageStatus(
    const HttpRequestPtr &req,
    std::function<void(const HttpResponsePtr &)> &&callback)
{
    (void)req;
    auto retention = globalRetentionService();
    if (retention == nullptr) {
        sendError(std::move(callback), k503ServiceUnavailable, "retention service not ready");
        return;
    }
    callback(HttpResponse::newHttpJsonResponse(retention->status()));
}

// GET /api/events?limit=200
void StorageController::listEvents(
    const HttpRequestPtr &req,
    std::function<void(const HttpResponsePtr &)> &&callback)
{
    int limit = 200;
    const auto limitStr = req->getParameter("limit");
    if (!limitStr.empty()) {
        try {
            limit = std::stoi(limitStr);
        } catch (const std::exception &) {
            limit = 200;
        }
    }
    limit = std::clamp(limit, 1, 1000);
    const std::string type = req->getParameter("type");

    try {
        Json::Value array(Json::arrayValue);
        for (const auto &ev : eventRepo()->list(limit, type)) {
            array.append(ev.toJson());
        }
        callback(HttpResponse::newHttpJsonResponse(array));
    } catch (const std::exception &e) {
        sendError(std::move(callback), k500InternalServerError, e.what());
    }
}

// GET /api/events/{id}
void StorageController::getEvent(
    const HttpRequestPtr &req,
    std::function<void(const HttpResponsePtr &)> &&callback)
{
    auto id = parseEventId(req->path());
    if (!id.has_value()) {
        sendError(std::move(callback), k400BadRequest, "invalid id");
        return;
    }
    try {
        auto ev = eventRepo()->findById(*id);
        if (!ev.has_value()) {
            sendError(std::move(callback), k404NotFound, "event not found");
            return;
        }
        callback(HttpResponse::newHttpJsonResponse(ev->toJson()));
    } catch (const std::exception &e) {
        sendError(std::move(callback), k500InternalServerError, e.what());
    }
}

// GET /api/events/{id}/snapshot
void StorageController::getSnapshot(
    const HttpRequestPtr &req,
    std::function<void(const HttpResponsePtr &)> &&callback)
{
    auto id = parseEventId(req->path());
    if (!id.has_value()) {
        sendError(std::move(callback), k400BadRequest, "invalid id");
        return;
    }
    auto retention = globalRetentionService();
    if (retention == nullptr) {
        sendError(std::move(callback), k503ServiceUnavailable, "retention service not ready");
        return;
    }

    try {
        auto ev = eventRepo()->findById(*id);
        if (!ev.has_value() || ev->snapshotFile.empty()) {
            sendError(std::move(callback), k404NotFound, "snapshot not found");
            return;
        }
        const auto path = retention->config().eventsDir() / ev->snapshotFile;
        if (!std::filesystem::exists(path)) {
            sendError(std::move(callback), k404NotFound, "snapshot file missing");
            return;
        }
        callback(HttpResponse::newFileResponse(path.string(), "", CT_IMAGE_JPG));
    } catch (const std::exception &e) {
        sendError(std::move(callback), k500InternalServerError, e.what());
    }
}

// GET /api/events/{id}/thermal
void StorageController::getThermal(
    const HttpRequestPtr &req,
    std::function<void(const HttpResponsePtr &)> &&callback)
{
    auto id = parseEventId(req->path());
    if (!id.has_value()) {
        sendError(std::move(callback), k400BadRequest, "invalid id");
        return;
    }
    auto retention = globalRetentionService();
    if (retention == nullptr) {
        sendError(std::move(callback), k503ServiceUnavailable, "retention service not ready");
        return;
    }

    try {
        auto ev = eventRepo()->findById(*id);
        if (!ev.has_value() || ev->thermalFile.empty()) {
            sendError(std::move(callback), k404NotFound, "thermal snapshot not found");
            return;
        }
        const auto path = retention->config().eventsDir() / ev->thermalFile;
        if (!std::filesystem::exists(path)) {
            sendError(std::move(callback), k404NotFound, "thermal file missing");
            return;
        }
        callback(HttpResponse::newFileResponse(path.string(), "", CT_APPLICATION_OCTET_STREAM));
    } catch (const std::exception &e) {
        sendError(std::move(callback), k500InternalServerError, e.what());
    }
}

// DELETE /api/events/{id}
void StorageController::deleteEvent(
    const HttpRequestPtr &req,
    std::function<void(const HttpResponsePtr &)> &&callback)
{
    auto id = parseEventId(req->path());
    if (!id.has_value()) {
        sendError(std::move(callback), k400BadRequest, "invalid id");
        return;
    }
    auto retention = globalRetentionService();
    if (retention == nullptr) {
        sendError(std::move(callback), k503ServiceUnavailable, "retention service not ready");
        return;
    }

    try {
        if (!retention->deleteEventById(*id)) {
            sendError(std::move(callback), k404NotFound, "event not found");
            return;
        }
        Json::Value resp;
        resp["deleted"] = true;
        resp["id"] = static_cast<Json::Int64>(*id);
        callback(HttpResponse::newHttpJsonResponse(resp));
    } catch (const std::exception &e) {
        sendError(std::move(callback), k500InternalServerError, e.what());
    }
}

}  // namespace o431
