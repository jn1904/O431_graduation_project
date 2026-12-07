#include "LiveHub.h"

#include <drogon/drogon.h>

#include <exception>
#include <map>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

namespace o431 {

LiveHub &LiveHub::camera()
{
    return camera("default");
}

LiveHub &LiveHub::camera(const std::string &device)
{
    static std::mutex mutex;
    static std::map<std::string, std::unique_ptr<LiveHub>> hubs;
    std::lock_guard<std::mutex> lock(mutex);

    auto it = hubs.find(device);
    if (it == hubs.end()) {
        it = hubs.emplace(device, std::unique_ptr<LiveHub>(new LiveHub())).first;
    }
    return *it->second;
}

LiveHub &LiveHub::telemetry()
{
    return telemetry("default");
}

LiveHub &LiveHub::telemetry(const std::string &device)
{
    static std::mutex mutex;
    static std::map<std::string, std::unique_ptr<LiveHub>> hubs;
    std::lock_guard<std::mutex> lock(mutex);

    auto it = hubs.find(device);
    if (it == hubs.end()) {
        it = hubs.emplace(device, std::unique_ptr<LiveHub>(new LiveHub())).first;
    }
    return *it->second;
}

LiveHub &LiveHub::vision()
{
    return vision("default");
}

LiveHub &LiveHub::vision(const std::string &device)
{
    static std::mutex mutex;
    static std::map<std::string, std::unique_ptr<LiveHub>> hubs;
    std::lock_guard<std::mutex> lock(mutex);

    auto it = hubs.find(device);
    if (it == hubs.end()) {
        it = hubs.emplace(device, std::unique_ptr<LiveHub>(new LiveHub())).first;
    }
    return *it->second;
}

void LiveHub::add(const drogon::WebSocketConnectionPtr &conn)
{
    std::lock_guard<std::mutex> lock(mutex_);
    viewers_.insert(conn);
    LOG_INFO << "live viewer connected, total = " << viewers_.size();
}

void LiveHub::remove(const drogon::WebSocketConnectionPtr &conn)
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

std::size_t LiveHub::size() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    std::size_t n = 0;
    for (const auto &v : viewers_) {
        if (!v.expired()) {
            ++n;
        }
    }
    return n;
}

void LiveHub::broadcast(const char *data, std::size_t len)
{
    broadcastMsg(data, len, drogon::WebSocketMessageType::Binary);
}

void LiveHub::broadcastText(const std::string &text)
{
    broadcastMsg(text.data(), text.size(), drogon::WebSocketMessageType::Text);
}

void LiveHub::broadcastMsg(const char *data, std::size_t len,
                           drogon::WebSocketMessageType type)
{
    if (data == nullptr || len == 0) {
        return;
    }

    /* 取一份订阅者列表（不持锁做网络 IO） */
    std::vector<drogon::WebSocketConnectionPtr> targets;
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

    if (targets.empty()) {
        return;
    }

    const std::string frame(data, len);
    for (const auto &viewer : targets) {
        try {
            viewer->send(frame, type);
        } catch (const std::exception &e) {
            LOG_WARN << "live broadcast failed: " << e.what();
        }
    }
}

}  // namespace o431
