#include "CameraService.h"

#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

#include <cmath>
#include <cstdlib>
#include <ctime>
#include <system_error>
#include <utility>

#include <drogon/drogon.h>

#include "AlarmService.h"

namespace o431 {

namespace {

long long wallMillis()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

std::string ffmpegBinary()
{
    const char *env = std::getenv("O431_FFMPEG");
    return (env != nullptr && *env != '\0') ? env : "ffmpeg";
}

/** 把 .mjpeg 转成 H.264 的 .mp4；成功返回 true。 */
bool convertToMp4(const std::string &input, const std::string &output, int fps)
{
    const std::string ffmpeg = ffmpegBinary();
    const std::string fpsStr = std::to_string(fps > 0 ? fps : 30);
    std::string scale = "scale=trunc(iw/2)*2:trunc(ih/2)*2";

    // 注意：不能在多线程进程里用 fork()+exec（会死锁），用 posix_spawnp。
    char *const argv[] = {
        const_cast<char *>(ffmpeg.c_str()),
        const_cast<char *>("-y"),
        const_cast<char *>("-nostdin"),
        const_cast<char *>("-loglevel"), const_cast<char *>("error"),
        const_cast<char *>("-f"), const_cast<char *>("mjpeg"),
        const_cast<char *>("-framerate"), const_cast<char *>(fpsStr.c_str()),
        const_cast<char *>("-i"), const_cast<char *>(input.c_str()),
        const_cast<char *>("-vf"), const_cast<char *>(scale.c_str()),
        const_cast<char *>("-c:v"), const_cast<char *>("libx264"),
        const_cast<char *>("-preset"), const_cast<char *>("veryfast"),
        const_cast<char *>("-pix_fmt"), const_cast<char *>("yuv420p"),
        const_cast<char *>("-movflags"), const_cast<char *>("+faststart"),
        const_cast<char *>("-an"),
        const_cast<char *>(output.c_str()),
        nullptr};

    pid_t pid = 0;
    if (::posix_spawnp(&pid, ffmpeg.c_str(), nullptr, nullptr, argv, environ) != 0) {
        return false;
    }

    int status = 0;
    if (::waitpid(pid, &status, 0) < 0) {
        return false;
    }
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

std::string withMp4Extension(const std::string &file)
{
    const std::string ext = ".mjpeg";
    if (file.size() > ext.size() &&
        file.compare(file.size() - ext.size(), ext.size(), ext) == 0) {
        return file.substr(0, file.size() - ext.size()) + ".mp4";
    }
    return file + ".mp4";
}

std::string segmentName(long long startMs, const std::string &provided)
{
    if (!provided.empty()) {
        return provided;
    }

    const std::time_t sec = static_cast<std::time_t>(startMs / 1000);
    std::tm tm{};
    localtime_r(&sec, &tm);
    char buf[48];
    std::strftime(buf, sizeof(buf), "录像 %m-%d %H:%M:%S", &tm);
    return buf;
}

}  // namespace

CameraService::CameraService(std::shared_ptr<RecordingRepository> repo,
                             std::filesystem::path dir,
                             int segmentSeconds,
                             std::string device)
    : repo_(std::move(repo)),
      dir_(std::move(dir)),
      segmentSeconds_(segmentSeconds > 0 ? segmentSeconds : 600),
      device_(std::move(device))
{
    std::error_code ec;
    std::filesystem::create_directories(dir_, ec);
    worker_ = std::thread([this]() { workerLoop(); });
    rotateWorker_ = std::thread([this]() { rotateLoop(); });
}

CameraService::~CameraService()
{
    stop_ = true;
    jobCv_.notify_all();
    if (worker_.joinable()) {
        worker_.join();
    }
    if (rotateWorker_.joinable()) {
        rotateWorker_.join();
    }

    std::lock_guard<std::mutex> lock(mutex_);
    if (recStream_.is_open()) {
        recStream_.flush();
        recStream_.close();
    }
}

void CameraService::onFrame(const char *data, std::size_t len,
                            uint16_t session, uint32_t tsMs)
{
    if (data == nullptr || len == 0) {
        return;
    }

    auto now = std::chrono::steady_clock::now();

    std::lock_guard<std::mutex> lock(mutex_);
    latest_.assign(data, data + len);
    hasFrame_ = true;
    lastFrameWallMs_ = wallMillis();

    /* 设备端时间戳：tsMs == 0 表示这一帧没有（旧固件发裸 JPEG） */
    if (tsMs != 0) {
        devSession_ = session;
        devTsMs_ = tsMs;
        hasDevTs_ = true;
    }

    if (fpsWindowStart_.time_since_epoch().count() == 0) {
        fpsWindowStart_ = now;
        fpsWindowFrames_ = 0;
    }
    ++fpsWindowFrames_;
    const auto elapsed =
        std::chrono::duration_cast<std::chrono::milliseconds>(now - fpsWindowStart_).count();
    if (elapsed >= 1000) {
        fps_ = static_cast<double>(fpsWindowFrames_) * 1000.0 / static_cast<double>(elapsed);
        fpsWindowStart_ = now;
        fpsWindowFrames_ = 0;
    }

    if (!recording_) {
        return;
    }

    // 到点先切段：当前分段交给后台转码，再由下一帧开启新分段，避免断流时产生 0 字节分段。
    rotateLocked();
    if (!recStream_.is_open()) {
        openSegmentLocked();
    }

    if (recStream_.is_open()) {
        recStream_.write(data, static_cast<std::streamsize>(len));
        ++segmentFrames_;
        ++recFrames_;
    }
}

std::optional<std::vector<char>> CameraService::latestFrame() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (!hasFrame_) {
        return std::nullopt;
    }
    return latest_;
}

Json::Value CameraService::status() const
{
    std::lock_guard<std::mutex> lock(mutex_);

    const auto nowMs = wallMillis();
    Json::Value json;
    json["online"] = hasFrame_ && (nowMs - lastFrameWallMs_ < 5000);
    json["fps"] = fps_;
    json["frameSize"] = static_cast<Json::Int64>(latest_.size());
    json["recording"] = recording_;
    json["device"] = device_;
    json["segmentSeconds"] = segmentSeconds_;
    json["pendingTranscodes"] = pendingJobs_;

    if (hasFrame_) {
        json["lastFrameAt"] = static_cast<Json::Int64>(lastFrameWallMs_);
        json["lastFrameAgoMs"] = static_cast<Json::Int64>(nowMs - lastFrameWallMs_);
    }

    // 设备端时间戳（来自统一帧头），前端用它和热成像按时间配对做融合。
    json["hasDeviceTs"] = hasDevTs_;
    json["session"] = static_cast<Json::UInt>(devSession_);
    json["timestampMs"] = static_cast<Json::UInt>(devTsMs_);

    if (recording_) {
        json["recordedFrames"] = static_cast<Json::Int64>(segmentFrames_);
        json["recordedMs"] = static_cast<Json::Int64>(
            segmentStartWallMs_ > 0 ? nowMs - segmentStartWallMs_ : 0);
        json["segmentStartedAt"] = static_cast<Json::Int64>(segmentStartWallMs_);
        json["recordingName"] = recName_;
    }
    return json;
}

bool CameraService::isRecording() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return recording_;
}

bool CameraService::startRecording(const std::string &name)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (recording_) {
        return false;
    }

    recName_ = name;
    recFrames_ = 0;
    recStart_ = std::chrono::steady_clock::now();
    recording_ = true;

    // 不在这里立刻建文件：第一帧到来时由 onFrame() 按需打开分段，避免 0 字节分段。
    return true;
}

std::optional<Recording> CameraService::stopRecording()
{
    SegmentJob job;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!recording_) {
            return std::nullopt;
        }
        recording_ = false;

        auto current = finalizeSegmentLocked();
        if (!current.has_value()) {
            return std::nullopt;
        }
        job = *current;
    }

    /* 最后一段同步转码，保持 /api/recordings/stop 返回该段信息的行为 */
    return processJob(job);
}

void CameraService::openSegmentLocked()
{
    if (!recording_) {
        return;
    }

    const long long startMs = wallMillis();
    segmentStartWallMs_ = startMs;
    segmentFrames_ = 0;
    recFile_ = device_ + "_seg_" + std::to_string(startMs) + ".mjpeg";
    recStream_.open(dir_ / recFile_, std::ios::binary | std::ios::trunc);

    if (!recStream_.is_open()) {
        LOG_ERROR << "camera: 无法创建录像分段 " << (dir_ / recFile_);
        recFile_.clear();
        segmentStartWallMs_ = 0;
        recording_ = false;
    }
}

std::optional<CameraService::SegmentJob> CameraService::finalizeSegmentLocked()
{
    if (!recStream_.is_open()) {
        return std::nullopt;
    }

    recStream_.flush();
    recStream_.close();

    SegmentJob job;
    job.mjpegFile = recFile_;
    job.startedAtMs = segmentStartWallMs_;
    job.endedAtMs = wallMillis();
    job.frameCount = segmentFrames_;
    job.durationMs = job.endedAtMs > job.startedAtMs ? job.endedAtMs - job.startedAtMs : 0;
    job.name = "[" + device_ + "] " + segmentName(job.startedAtMs, recName_);

    if (job.durationMs > 0) {
        job.fps = static_cast<int>(std::lround(static_cast<double>(job.frameCount) * 1000.0 /
                                               static_cast<double>(job.durationMs)));
    }
    if (job.fps <= 0) {
        job.fps = 30;
    }
    if (job.fps > 60) {
        job.fps = 60;
    }

    recFile_.clear();
    segmentStartWallMs_ = 0;
    segmentFrames_ = 0;

    if (job.frameCount <= 0) {
        std::error_code ec;
        std::filesystem::remove(dir_ / job.mjpegFile, ec);
        return std::nullopt;
    }

    return job;
}

void CameraService::enqueueJobLocked(const SegmentJob &job)
{
    {
        std::lock_guard<std::mutex> jobLock(jobMutex_);
        jobs_.push_back(job);
    }
    ++pendingJobs_;
    jobCv_.notify_one();
}

void CameraService::rotateLocked()
{
    if (!recording_ || !recStream_.is_open() || segmentStartWallMs_ <= 0) {
        return;
    }
    if (wallMillis() - segmentStartWallMs_ <
        static_cast<long long>(segmentSeconds_) * 1000LL) {
        return;
    }

    if (auto job = finalizeSegmentLocked()) {
        enqueueJobLocked(*job);
    }
    /* 新分段由下一帧到来时再创建（见 onFrame），避免空分段。 */
}

// 分段轮转不能只靠 onFrame：断流时没有新帧，这里定时检查到点就切段。
void CameraService::rotateLoop()
{
    while (!stop_.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        std::lock_guard<std::mutex> lock(mutex_);
        rotateLocked();
    }
}

void CameraService::workerLoop()
{
    while (true) {
        SegmentJob job;
        {
            std::unique_lock<std::mutex> lock(jobMutex_);
            jobCv_.wait(lock, [this]() { return stop_.load() || !jobs_.empty(); });
            if (jobs_.empty()) {
                if (stop_.load()) {
                    return;
                }
                continue;
            }
            job = jobs_.front();
            jobs_.pop_front();
        }

        (void)processJob(job);

        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (pendingJobs_ > 0) {
                --pendingJobs_;
            }
        }
    }
}

std::optional<Recording> CameraService::processJob(const SegmentJob &job)
{
    /* 先判断这段是否落在报警保护窗口内（决定 pinned / event_id） */
    bool pinned = false;
    long long eventId = 0;
    if (auto alarm = globalAlarmService()) {
        if (auto id = alarm->eventCovering(job.startedAtMs, job.endedAtMs)) {
            pinned = true;
            eventId = *id;
        }
    }

    const std::filesystem::path mjpegPath = dir_ / job.mjpegFile;
    std::string finalFile = job.mjpegFile;
    std::error_code ec;

    if (std::filesystem::exists(mjpegPath)) {
        const std::string mp4File = withMp4Extension(job.mjpegFile);
        const std::filesystem::path mp4Path = dir_ / mp4File;

        if (convertToMp4(mjpegPath.string(), mp4Path.string(), job.fps) &&
            std::filesystem::exists(mp4Path) &&
            std::filesystem::file_size(mp4Path, ec) > 0) {
            std::filesystem::remove(mjpegPath, ec);
            finalFile = mp4File;
        } else {
            LOG_WARN << "camera: 分段转码失败，保留 mjpeg: " << job.mjpegFile;
        }
    }

    const auto finalPath = dir_ / finalFile;
    const auto size = std::filesystem::file_size(finalPath, ec);
    const long long sizeBytes = ec ? 0 : static_cast<long long>(size);

    try {
        return repo_->create(job.name, finalFile, job.fps, job.frameCount, sizeBytes,
                             job.durationMs, job.startedAtMs, job.endedAtMs,
                             pinned ? "alarm" : "video", pinned, eventId);
    } catch (const std::exception &e) {
        LOG_ERROR << "camera: 录像分段落库失败: " << e.what();
        return std::nullopt;
    }
}

std::filesystem::path CameraService::recordingPath(const std::string &file) const
{
    return dir_ / file;
}

}  // namespace o431
