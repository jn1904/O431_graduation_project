#include "CameraWsController.h"

#include <drogon/drogon.h>

#include <cstdlib>
#include <exception>
#include <vector>

#include "CameraService.h"

using namespace drogon;

namespace o431 {

std::string CameraWsController::cameraToken()
{
    const char *env = std::getenv("O431_CAM_TOKEN");
    return env != nullptr ? env : "o431-cam-token";
}

void CameraWsController::handleNewConnection(const HttpRequestPtr &req,
                                             const WebSocketConnectionPtr &conn)
{
    const bool isUpload = req->path().rfind("/api/camera/upload", 0) == 0;
    LOG_INFO << "WS new connection: path=[" << req->path() << "] token=["
             << req->getParameter("token") << "] isUpload=" << isUpload;
    if (isUpload) {
        if (req->getParameter("token") != cameraToken()) {
            LOG_WARN << "camera uploader rejected: bad token from " << conn->peerAddr().toIp();
            conn->shutdown(CloseCode::kViolation, "bad token");
            return;
        }
        LOG_INFO << "camera uploader connected: " << conn->peerAddr().toIp();
        return;
    }

    std::lock_guard<std::mutex> lock(mutex_);
    viewers_.insert(conn);
    LOG_INFO << "camera viewer connected, total = " << viewers_.size();
}

void CameraWsController::handleNewMessage(const WebSocketConnectionPtr &conn,
                                          std::string &&message,
                                          const WebSocketMessageType &type)
{
    (void)conn;
    if (type != WebSocketMessageType::Binary || message.empty()) {
        return;
    }

    auto service = globalCameraService();
    if (service != nullptr) {
        service->onFrame(message.data(), message.size());
    }

    // 取一份订阅者列表（不持锁做网络 IO）
    std::vector<WebSocketConnectionPtr> targets;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto it = viewers_.begin(); it != viewers_.end();) {
            if (auto viewer = it->lock()) {
                targets.push_back(std::move(viewer));
                ++it;
            } else {
                it = viewers_.erase(it);
            }
        }
    }

    for (const auto &viewer : targets) {
        try {
            viewer->send(message, WebSocketMessageType::Binary);
        } catch (const std::exception &e) {
            LOG_WARN << "broadcast to viewer failed: " << e.what();
        }
    }
}

void CameraWsController::handleConnectionClosed(const WebSocketConnectionPtr &conn)
{
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto it = viewers_.begin(); it != viewers_.end();) {
        if (it->expired() || it->lock() == conn) {
            it = viewers_.erase(it);
        } else {
            ++it;
        }
    }
}

}  // namespace o431
