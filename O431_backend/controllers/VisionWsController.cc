#include "VisionWsController.h"

#include <drogon/drogon.h>

#include "LiveHub.h"

using namespace drogon;

namespace o431 {

void VisionWsController::handleNewConnection(const HttpRequestPtr &req,
                                             const WebSocketConnectionPtr &conn)
{
    (void)req;
    LiveHub::vision().add(conn);
    LOG_INFO << "vision viewer connected, total = " << LiveHub::vision().size();
}

void VisionWsController::handleNewMessage(const WebSocketConnectionPtr &conn,
                                          std::string &&message,
                                          const WebSocketMessageType &type)
{
    (void)conn;
    (void)message;
    (void)type;
    /* 只下行：不做任何处理 */
}

void VisionWsController::handleConnectionClosed(const WebSocketConnectionPtr &conn)
{
    LiveHub::vision().remove(conn);
}

}  // namespace o431
