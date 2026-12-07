#include "CameraWsController.h"

#include <drogon/drogon.h>

#include <cstdlib>
#include <memory>
#include <string>

#include "CameraService.h"
#include "DeviceRegistry.h"
#include "LiveHub.h"
#include "TelemetryFrame.h"
#include "VisionService.h"

using namespace drogon;

namespace o431 {

std::string CameraWsController::cameraToken()
{
    const char *env = std::getenv("O431_CAM_TOKEN");
    return env != nullptr ? env : "o431-cam-token";
}

// WS 连接建立：上传端校验 token，订阅端登记到 LiveHub::camera
void CameraWsController::handleNewConnection(const HttpRequestPtr &req,
                                             const WebSocketConnectionPtr &conn)
{
    const bool isUpload = req->path().rfind("/api/camera/upload", 0) == 0;
    std::string device = req->getParameter("device");
    if (device.empty()) {
        // 旧固件不带 device：单设备部署时归到最后上报 status 的设备
        if (auto registry = globalDeviceRegistry()) {
            device = registry->lastDeviceId();
        }
    }
    device = DeviceRegistry::normalize(device);

    conn->setContext(std::make_shared<std::string>(device));

    LOG_INFO << "WS new connection: path=[" << req->path() << "] token=["
             << req->getParameter("token") << "] device=[" << device
             << "] isUpload=" << isUpload;

    if (isUpload) {
        if (req->getParameter("token") != cameraToken()) {
            LOG_WARN << "camera uploader rejected: bad token from " << conn->peerAddr().toIp();
            conn->shutdown(CloseCode::kViolation, "bad token");
            return;
        }
        LOG_INFO << "camera uploader connected: " << conn->peerAddr().toIp()
                 << " device=" << device;
        return;
    }

    LiveHub::camera(device).add(conn);
    LOG_INFO << "camera viewer connected, device=" << device
             << ", total = " << LiveHub::camera(device).size();
}

// 收到相机帧：写入 CameraService 并广播给浏览器
void CameraWsController::handleNewMessage(const WebSocketConnectionPtr &conn,
                                          std::string &&message,
                                          const WebSocketMessageType &type)
{
    (void)conn;
    if (type != WebSocketMessageType::Binary || message.empty()) {
        return;
    }

    // 解析统一帧头：旧固件裸 JPEG 会被 parseFrame 包装成 VideoJpeg（兼容新旧固件）
    auto parsed = parseFrame(message);
    if (!parsed || parsed->type != FrameType::VideoJpeg) {
        LOG_WARN << "camera: 帧格式不合法或类型不对, " << message.size() << " 字节";
        return;
    }

    std::string device = "default";
    if (auto stored = conn->getContext<std::string>()) {
        device = *stored;
    }

    auto registry = globalDeviceRegistry();
    auto ctx = (registry != nullptr) ? registry->getOrCreate(device) : nullptr;

    if (ctx && ctx->camera) {
        // 录像写 payload（纯 JPEG），广播转发原始 message 以保留时间戳
        ctx->camera->onFrame(parsed->payload.data(), parsed->payload.size(),
                             parsed->session, parsed->timestampMs);
    }

    LiveHub::camera(device).broadcast(message.data(), message.size());

    // YOLO 检测（独立 Python 服务，内部限速；关闭时不发请求）
    if (ctx && ctx->vision) {
        ctx->vision->submitFrame(parsed->payload.data(), parsed->payload.size());
    }
}

void CameraWsController::handleConnectionClosed(const WebSocketConnectionPtr &conn)
{
    std::string device = "default";
    if (auto stored = conn->getContext<std::string>()) {
        device = *stored;
    }
    LiveHub::camera(device).remove(conn);
}

}  // namespace o431
