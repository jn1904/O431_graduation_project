#pragma once

#include <json/json.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "Recording.h"
#include "RecordingRepository.h"

namespace o431 {

// 摄像头运行时状态 + 分段录像：按 segmentSeconds 切段，后台转 H.264 并写 SQLite。
class CameraService {
  public:
    CameraService(std::shared_ptr<RecordingRepository> repo,
                  std::filesystem::path dir,
                  int segmentSeconds = 600,
                  std::string device = "default");
    ~CameraService();

    CameraService(const CameraService &) = delete;
    CameraService &operator=(const CameraService &) = delete;

    // 处理一帧纯 JPEG 负载（线程安全）；session/tsMs 来自统一帧头，旧固件裸 JPEG 时 tsMs 传 0。
    void onFrame(const char *data, std::size_t len, uint16_t session, uint32_t tsMs);

    /** 最新一帧的副本，没有则返回 nullopt。 */
    std::optional<std::vector<char>> latestFrame() const;

    /** 摄像头状态（在线、fps、录像分段信息...）。 */
    Json::Value status() const;

    bool isRecording() const;

    /** 开始/恢复录制；已在录制中返回 false。name 为空时自动按时间命名。 */
    bool startRecording(const std::string &name);

    /** 停止录制：当前分段同步转码并落库，返回该段信息。 */
    std::optional<Recording> stopRecording();

    /** 录像文件的绝对路径。 */
    std::filesystem::path recordingPath(const std::string &file) const;

    std::filesystem::path directory() const
    {
        return dir_;
    }

    const std::string &device() const
    {
        return device_;
    }

  private:
    struct SegmentJob {
        std::string mjpegFile;
        std::string name;
        long long startedAtMs = 0;
        long long endedAtMs = 0;
        long long frameCount = 0;
        int fps = 30;
        long long durationMs = 0;
    };

    // 打开一个新录像分段文件。
    void openSegmentLocked();
    // 关闭并结算当前分段。
    std::optional<SegmentJob> finalizeSegmentLocked();
    // 把分段加入后台转码队列。
    void enqueueJobLocked(const SegmentJob &job);
    // 到点切段并把当前分段交给转码队列。
    void rotateLocked();
    // 转码分段并落库（含报警保护窗口判断）。
    std::optional<Recording> processJob(const SegmentJob &job);
    // 后台转码线程。
    void workerLoop();
    // 定时轮转线程。
    void rotateLoop();

    std::shared_ptr<RecordingRepository> repo_;
    std::filesystem::path dir_;
    int segmentSeconds_;
    std::string device_;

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

    long long segmentStartWallMs_ = 0;
    long long segmentFrames_ = 0;

    /* 转码队列 + 分段轮转 */
    std::thread worker_;
    std::thread rotateWorker_;
    std::mutex jobMutex_;
    std::condition_variable jobCv_;
    std::deque<SegmentJob> jobs_;
    std::atomic<bool> stop_{false};
    int pendingJobs_ = 0;  /* 受 mutex_ 保护，仅用于状态展示 */
};

/** 全局单例（main.cc 里创建，controller 里使用）。 */
inline std::shared_ptr<CameraService> &globalCameraService()
{
    static std::shared_ptr<CameraService> instance;
    return instance;
}

}  // namespace o431
