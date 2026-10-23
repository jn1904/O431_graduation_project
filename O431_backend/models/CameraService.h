#pragma once

#include <json/json.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "Recording.h"
#include "RecordingRepository.h"

namespace o431 {

/**
 * @brief 摄像头的运行时状态：最新一帧 + 录像控制。
 *
 * ESP32-CAM 每上传一帧就调用 onFrame()；前端通过 latestFrame()/status() 读，
 * 录制时把帧顺序追加写入一个 .mjpeg 文件，停止时把元数据写进 SQLite。
 */
class CameraService {
  public:
    CameraService(std::shared_ptr<RecordingRepository> repo, std::filesystem::path dir);

    /**
     * 处理一帧 JPEG（线程安全）。
     *
     * data 必须是**纯 JPEG 负载**（不含统一帧头）—— 录像文件里写的就是它。
     * session/tsMs 来自设备端统一帧头，用于和热成像按时间配对做融合；
     * 旧固件发裸 JPEG 时传 0，表示这一帧没有时间戳。
     */
    void onFrame(const char *data, std::size_t len, uint16_t session, uint32_t tsMs);

    /** 最新一帧的副本，没有则返回 nullopt。 */
    std::optional<std::vector<char>> latestFrame() const;

    /** 摄像头状态（在线、fps、是否录制中...）。 */
    Json::Value status() const;

    bool isRecording() const;

    /** 开始录制；已在录制中返回 false。 */
    bool startRecording(const std::string &name);

    /** 停止录制并落库，返回录像信息。 */
    std::optional<Recording> stopRecording();

    /** 录像文件的绝对路径。 */
    std::filesystem::path recordingPath(const std::string &file) const;

    std::filesystem::path directory() const
    {
        return dir_;
    }

  private:
    std::shared_ptr<RecordingRepository> repo_;
    std::filesystem::path dir_;

    mutable std::mutex mutex_;
    std::vector<char> latest_;
    bool hasFrame_ = false;
    long long lastFrameWallMs_ = 0;

    /* 设备端时间戳（来自统一帧头），用来和热成像按时间配对做融合 */
    uint16_t devSession_ = 0;
    uint32_t devTsMs_ = 0;
    bool hasDevTs_ = false;

    std::chrono::steady_clock::time_point fpsWindowStart_{};
    long long fpsWindowFrames_ = 0;
    double fps_ = 0.0;

    bool recording_ = false;
    std::string recName_;
    std::string recFile_;
    std::ofstream recStream_;
    long long recFrames_ = 0;
    std::chrono::steady_clock::time_point recStart_{};
};

/** 全局单例（main.cc 里创建，controller 里使用）。 */
inline std::shared_ptr<CameraService> &globalCameraService()
{
    static std::shared_ptr<CameraService> instance;
    return instance;
}

}  // namespace o431
