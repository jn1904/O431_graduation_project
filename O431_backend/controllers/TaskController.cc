#include "TaskController.h"

#include <drogon/drogon.h>

#include <exception>

using namespace drogon;

namespace o431 {

TaskRepository TaskController::repo() const
{
    // 运行期取数据库客户端（由 main.cc 的 addDbClient 注册）
    return TaskRepository(app().getDbClient("default"));
}

std::optional<long long> TaskController::parseId(const HttpRequestPtr &req)
{
    // 路由是 /api/tasks/{id}，这里从路径最后一段取 id。
    const auto &path = req->path();
    const auto pos = path.find_last_of('/');
    if (pos == std::string::npos || pos + 1 >= path.size()) {
        return std::nullopt;
    }
    try {
        return std::stoll(path.substr(pos + 1));
    } catch (const std::exception &) {
        return std::nullopt;
    }
}

void TaskController::sendError(std::function<void(const HttpResponsePtr &)> &&callback,
                               HttpStatusCode code,
                               const std::string &message)
{
    Json::Value body;
    body["error"] = message;
    auto resp = HttpResponse::newHttpJsonResponse(body);
    resp->setStatusCode(code);
    callback(resp);
}

// GET /api/tasks
void TaskController::list(const HttpRequestPtr &req,
                          std::function<void(const HttpResponsePtr &)> &&callback)
{
    std::optional<bool> done;
    const auto &filter = req->getParameter("done");
    if (filter == "true" || filter == "1") {
        done = true;
    } else if (filter == "false" || filter == "0") {
        done = false;
    }

    try {
        Json::Value array(Json::arrayValue);
        for (const auto &task : repo().list(done)) {
            array.append(task.toJson());
        }
        callback(HttpResponse::newHttpJsonResponse(array));
    } catch (const std::exception &e) {
        sendError(std::move(callback), k500InternalServerError, e.what());
    }
}

// POST /api/tasks
void TaskController::create(const HttpRequestPtr &req,
                            std::function<void(const HttpResponsePtr &)> &&callback)
{
    auto json = req->getJsonObject();
    if (!json || !(*json)["title"].isString() || (*json)["title"].asString().empty()) {
        sendError(std::move(callback), k400BadRequest, "title is required");
        return;
    }

    const auto title = (*json)["title"].asString();
    const auto description = (*json).get("description", "").asString();

    try {
        auto task = repo().create(title, description);
        if (!task.has_value()) {
            sendError(std::move(callback), k500InternalServerError, "failed to create task");
            return;
        }
        auto resp = HttpResponse::newHttpJsonResponse(task->toJson());
        resp->setStatusCode(k201Created);
        callback(resp);
    } catch (const std::exception &e) {
        sendError(std::move(callback), k500InternalServerError, e.what());
    }
}

// GET /api/tasks/{id}
void TaskController::getOne(const HttpRequestPtr &req,
                            std::function<void(const HttpResponsePtr &)> &&callback)
{
    auto id = parseId(req);
    if (!id.has_value()) {
        sendError(std::move(callback), k400BadRequest, "invalid id");
        return;
    }

    try {
        auto task = repo().findById(*id);
        if (!task.has_value()) {
            sendError(std::move(callback), k404NotFound, "task not found");
            return;
        }
        callback(HttpResponse::newHttpJsonResponse(task->toJson()));
    } catch (const std::exception &e) {
        sendError(std::move(callback), k500InternalServerError, e.what());
    }
}

// PUT /api/tasks/{id}
void TaskController::replace(const HttpRequestPtr &req,
                             std::function<void(const HttpResponsePtr &)> &&callback)
{
    auto id = parseId(req);
    if (!id.has_value()) {
        sendError(std::move(callback), k400BadRequest, "invalid id");
        return;
    }

    auto json = req->getJsonObject();
    if (!json || !(*json)["title"].isString() || (*json)["title"].asString().empty()) {
        sendError(std::move(callback), k400BadRequest, "title is required");
        return;
    }

    const auto title = (*json)["title"].asString();
    const auto description = (*json).get("description", "").asString();
    const bool done = (*json).get("done", false).asBool();

    try {
        auto task = repo().replace(*id, title, description, done);
        if (!task.has_value()) {
            sendError(std::move(callback), k404NotFound, "task not found");
            return;
        }
        callback(HttpResponse::newHttpJsonResponse(task->toJson()));
    } catch (const std::exception &e) {
        sendError(std::move(callback), k500InternalServerError, e.what());
    }
}

// DELETE /api/tasks/{id}
void TaskController::remove(const HttpRequestPtr &req,
                            std::function<void(const HttpResponsePtr &)> &&callback)
{
    auto id = parseId(req);
    if (!id.has_value()) {
        sendError(std::move(callback), k400BadRequest, "invalid id");
        return;
    }

    try {
        if (!repo().remove(*id)) {
            sendError(std::move(callback), k404NotFound, "task not found");
            return;
        }
        Json::Value body;
        body["deleted"] = true;
        body["id"] = static_cast<Json::Int64>(*id);
        callback(HttpResponse::newHttpJsonResponse(body));
    } catch (const std::exception &e) {
        sendError(std::move(callback), k500InternalServerError, e.what());
    }
}

}  // namespace o431
