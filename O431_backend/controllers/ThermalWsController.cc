#include "ThermalWsController.h"

#include <drogon/drogon.h>

#include <cstdlib>

#include "LiveHub.h"
#include "TelemetryFrame.h"
#include "ThermalService.h"

using namespace drogon;

namespace o431 {

std::string ThermalWsController::deviceToken()
{
    /* 设备和摄像头是同一块板子，复用同一个 token */
    const char *env = std::getenv("O431_CAM_TOKEN");
    return env != nullptr ? env : "o431-cam-token";
}

void ThermalWsController::handleNewConnection(const HttpRequestPtr &req,
                                              const WebSocketConnectionPtr &conn)
{
    const bool isUpload = req->path().rfind("/api/telemetry/upload", 0) == 0;

    if (isUpload) {
        if (req->getParameter("token") != deviceToken()) {
            LOG_WARN << "telemetry uploader rejected: bad token from "
                     << conn->peerAddr().toIp();
            conn->shutdown(CloseCode::kViolation, "bad token");
            return;
        }
        LOG_INFO << "telemetry uploader connected: " << conn->peerAddr().toIp();
        return;
    }

    LiveHub::telemetry().add(conn);
    LOG_INFO << "telemetry viewer connected, total = " << LiveHub::telemetry().size();
}

void ThermalWsController::handleNewMessage(const WebSocketConnectionPtr &conn,
                                           std::string &&message,
                                           const WebSocketMessageType &type)
{
    (void)conn;
    if (type != WebSocketMessageType::Binary || message.empty()) {
        return;
    }

    auto parsed = parseFrame(message);
    if (!parsed) {
        /* 格式/校验和不对：丢掉并记一次，避免脏数据往下游传 */
        LOG_WARN << "telemetry: 帧格式不合法, " << message.size() << " 字节";
        return;
    }

    auto service = globalThermalService();
    if (service != nullptr) {
        if (parsed->type == FrameType::Thermal) {
            service->onThermal(parsed->payload.data(), parsed->payload.size(),
                               parsed->session, parsed->timestampMs);
        } else if (parsed->type == FrameType::Env) {
            service->onEnv(parsed->payload, parsed->session, parsed->timestampMs);
        } else {
            /* 视频帧不该走这条连接 */
            LOG_WARN << "telemetry: 收到非遥测帧 type=" << (int)parsed->type;
            return;
        }
    }

    /* 原样转发（连着头部里的 session / 时间戳），前端两路可以用同一个解析器 */
    LiveHub::telemetry().broadcast(message.data(), message.size());
}

void ThermalWsController::handleConnectionClosed(const WebSocketConnectionPtr &conn)
{
    LiveHub::telemetry().remove(conn);
}

}  // namespace o431
