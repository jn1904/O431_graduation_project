#include "ThermalWsController.h"

#include <drogon/drogon.h>

#include <cstdlib>
#include <memory>
#include <string>

#include "DeviceRegistry.h"
#include "LiveHub.h"
#include "TelemetryFrame.h"
#include "ThermalService.h"

using namespace drogon;

namespace o431 {

std::string ThermalWsController::deviceToken()
{
    // 设备和摄像头是同一块板子，复用同一个 token
    const char *env = std::getenv("O431_CAM_TOKEN");
    return env != nullptr ? env : "o431-cam-token";
}

// WS 连接建立：上传端校验 token，订阅端登记到 LiveHub::telemetry
void ThermalWsController::handleNewConnection(const HttpRequestPtr &req,
                                              const WebSocketConnectionPtr &conn)
{
    const bool isUpload = req->path().rfind("/api/telemetry/upload", 0) == 0;
    std::string device = req->getParameter("device");
    if (device.empty()) {
        if (auto registry = globalDeviceRegistry()) {
            device = registry->lastDeviceId();
        }
    }
    device = DeviceRegistry::normalize(device);

    conn->setContext(std::make_shared<std::string>(device));

    if (isUpload) {
        if (req->getParameter("token") != deviceToken()) {
            LOG_WARN << "telemetry uploader rejected: bad token from "
                     << conn->peerAddr().toIp();
            conn->shutdown(CloseCode::kViolation, "bad token");
            return;
        }
        LOG_INFO << "telemetry uploader connected: " << conn->peerAddr().toIp()
                 << " device=" << device;
        return;
    }

    LiveHub::telemetry(device).add(conn);
    LOG_INFO << "telemetry viewer connected, device=" << device
             << ", total = " << LiveHub::telemetry(device).size();
}

// 收到遥测帧：按类型写入 ThermalService 并广播给浏览器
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
        // 格式/校验和不对：丢掉并记一次，避免脏数据往下游传
        LOG_WARN << "telemetry: 帧格式不合法, " << message.size() << " 字节";
        return;
    }

    std::string device = "default";
    if (auto stored = conn->getContext<std::string>()) {
        device = *stored;
    }

    auto registry = globalDeviceRegistry();
    auto ctx = (registry != nullptr) ? registry->getOrCreate(device) : nullptr;

    if (ctx && ctx->thermal) {
        if (parsed->type == FrameType::Thermal) {
            ctx->thermal->onThermal(parsed->payload.data(), parsed->payload.size(),
                                    parsed->session, parsed->timestampMs);
        } else if (parsed->type == FrameType::Env) {
            ctx->thermal->onEnv(parsed->payload, parsed->session, parsed->timestampMs);
        } else {
            // 视频帧不该走这条连接
            LOG_WARN << "telemetry: 收到非遥测帧 type=" << (int)parsed->type;
            return;
        }
    }

    // 原样转发（连着头部里的 session/时间戳），前端两路可用同一解析器
    LiveHub::telemetry(device).broadcast(message.data(), message.size());
}

void ThermalWsController::handleConnectionClosed(const WebSocketConnectionPtr &conn)
{
    std::string device = "default";
    if (auto stored = conn->getContext<std::string>()) {
        device = *stored;
    }
    LiveHub::telemetry(device).remove(conn);
}

}  // namespace o431
