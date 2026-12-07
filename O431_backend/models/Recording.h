#pragma once

#include <json/json.h>
#include <string>

namespace o431 {

/** 一段录像（磁盘上一个 .mp4/.mjpeg 文件 + SQLite 元数据）。 */
struct Recording {
    long long id = 0;
    std::string name;
    std::string file;  // 相对文件名，如 seg_1760000000000.mp4
    long long frameCount = 0;
    int fps = 30;
    long long sizeBytes = 0;
    long long durationMs = 0;
    std::string createdAt;

    long long startedAtMs = 0;  // 服务器墙钟（毫秒）
    long long endedAtMs = 0;
    std::string kind = "video";  // video / alarm
    bool pinned = false;         // 报警片段，普通留存不清理
    long long eventId = 0;       // 关联 alarm_events.id（0 = 无）

    Json::Value toJson() const;
};

}  // namespace o431
