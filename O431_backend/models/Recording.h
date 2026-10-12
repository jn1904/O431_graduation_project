#pragma once

#include <json/json.h>
#include <string>

namespace o431 {

/** 一次录像（磁盘上一个 .mjpeg 文件 + SQLite 元数据）。 */
struct Recording {
    long long id = 0;
    std::string name;
    std::string file;  // 相对文件名，如 rec_1760000000.mjpeg
    long long frameCount = 0;
    int fps = 30;
    long long sizeBytes = 0;
    long long durationMs = 0;
    std::string createdAt;

    Json::Value toJson() const;
};

}  // namespace o431
