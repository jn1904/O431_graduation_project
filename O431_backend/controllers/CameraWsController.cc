#include "CameraWsController.h"

#include <drogon/drogon.h>

#include <cstdlib>

#include "CameraService.h"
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

    LiveHub::camera().add(conn);
    LOG_INFO << "camera viewer connected, total = " << LiveHub::camera().size();
}

void CameraWsController::handleNewMessage(const WebSocketConnectionPtr &conn,
                                          std::string &&message,
                                          const WebSocketMessageType &type)
{
    (void)conn;
    if (type != WebSocketMessageType::Binary || message.empty()) {
        return;
    }

    /*
     * 解析统一帧头。旧固件直接发裸 JPEG —— parseFrame() 会把那种情况包装成
     * type=VideoJpeg、timestampMs=0 的帧，所以新旧固件都能收（方便先升后端）。
     */
    auto parsed = parseFrame(message);
    if (!parsed || parsed->type != FrameType::VideoJpeg) {
        LOG_WARN << "camera: 帧格式不合法或类型不对, " << message.size() << " 字节";
        return;
    }

    auto service = globalCameraService();
    if (service != nullptr) {
        /* 传的是 payload（纯 JPEG）：录像文件里写的就是它，不带帧头。
           下面广播转发的是原始 message —— 新固件带帧头，前端因此能拿到
           时间戳；旧固件的情况下 message 就是裸 JPEG，前端按老方式处理。 */
        service->onFrame(parsed->payload.data(), parsed->payload.size(),
                         parsed->session, parsed->timestampMs);
    }

    LiveHub::camera().broadcast(message.data(), message.size());

    /* YOLO 检测（独立 Python 服务，内部限速；开关关闭时不发请求） */
    if (auto vision = globalVisionService()) {
        vision->submitFrame(parsed->payload.data(), parsed->payload.size());
    }
}

void CameraWsController::handleConnectionClosed(const WebSocketConnectionPtr &conn)
{
    LiveHub::camera().remove(conn);
}

}  // namespace o431
