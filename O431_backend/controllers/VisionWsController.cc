#include "VisionWsController.h"

#include <drogon/drogon.h>

#include <memory>
#include <string>

#include "DeviceRegistry.h"
#include "LiveHub.h"

using namespace drogon;

namespace o431 {

// 订阅端连接：登记到 LiveHub::vision
void VisionWsController::handleNewConnection(const HttpRequestPtr &req,
                                             const WebSocketConnectionPtr &conn)
{
    const std::string device = DeviceRegistry::normalize(req->getParameter("device"));

    conn->setContext(std::make_shared<std::string>(device));
    LiveHub::vision(device).add(conn);
    LOG_INFO << "vision viewer connected, device=" << device
             << ", total = " << LiveHub::vision(device).size();
}

void VisionWsController::handleNewMessage(const WebSocketConnectionPtr &conn,
                                          std::string &&message,
                                          const WebSocketMessageType &type)
{
    (void)conn;
    (void)message;
    (void)type;
    // 只下行：不做任何处理
}

void VisionWsController::handleConnectionClosed(const WebSocketConnectionPtr &conn)
{
    std::string device = "default";
    if (auto stored = conn->getContext<std::string>()) {
        device = *stored;
    }
    LiveHub::vision(device).remove(conn);
}

}  // namespace o431
