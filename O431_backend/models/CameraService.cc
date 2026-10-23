#include "CameraService.h"

#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

#include <cmath>
#include <cstdlib>
#include <ctime>
#include <utility>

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

std::string defaultRecordingName()
{
    std::time_t now = std::time(nullptr);
    std::tm tm{};
#if defined(_WIN32)
    localtime_s(&tm, &now);
#else
    localtime_r(&now, &tm);
#endif
    char buf[32];
    std::strftime(buf, sizeof(buf), "录像 %m-%d %H:%M:%S", &tm);
    return buf;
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

}  // namespace

CameraService::CameraService(std::shared_ptr<RecordingRepository> repo,
                             std::filesystem::path dir)
    : repo_(std::move(repo)), dir_(std::move(dir))
{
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

    if (recording_ && recStream_.is_open()) {
        recStream_.write(data, static_cast<std::streamsize>(len));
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

    if (hasFrame_) {
        json["lastFrameAt"] = static_cast<Json::Int64>(lastFrameWallMs_);
        json["lastFrameAgoMs"] = static_cast<Json::Int64>(nowMs - lastFrameWallMs_);
    }

    /* 设备端时间戳（来自统一帧头），前端用它和热成像按时间配对做融合。
       hasDeviceTs=false 说明设备还在发旧格式（裸 JPEG，没有时间戳）。 */
    json["hasDeviceTs"] = hasDevTs_;
    json["session"] = static_cast<Json::UInt>(devSession_);
    json["timestampMs"] = static_cast<Json::UInt>(devTsMs_);

    if (recording_) {
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                                 std::chrono::steady_clock::now() - recStart_)
                                 .count();
        json["recordedFrames"] = static_cast<Json::Int64>(recFrames_);
        json["recordedMs"] = static_cast<Json::Int64>(elapsed);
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

    const auto ts = static_cast<long long>(std::time(nullptr));
    recFile_ = "rec_" + std::to_string(ts) + ".mjpeg";
    recStream_.open(dir_ / recFile_, std::ios::binary | std::ios::trunc);
    if (!recStream_.is_open()) {
        return false;
    }

    recName_ = name.empty() ? defaultRecordingName() : name;
    recFrames_ = 0;
    recStart_ = std::chrono::steady_clock::now();
    recording_ = true;
    return true;
}

std::optional<Recording> CameraService::stopRecording()
{
    std::string name;
    std::string mjpegFile;
    std::filesystem::path mjpegPath;
    long long frames = 0;
    long long durationMs = 0;
    int fps = 0;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!recording_) {
            return std::nullopt;
        }

        recStream_.flush();
        recStream_.close();
        recording_ = false;

        durationMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                         std::chrono::steady_clock::now() - recStart_)
                         .count();
        frames = recFrames_;
        name = recName_;
        mjpegFile = recFile_;
        mjpegPath = dir_ / mjpegFile;

        fps = durationMs > 0
                  ? static_cast<int>(std::lround(static_cast<double>(frames) * 1000.0 /
                                                 static_cast<double>(durationMs)))
                  : 0;
        if (fps <= 0) {
            fps = 30;
        }
    }

    // 转 MP4；失败则保留 .mjpeg 作为兜底
    std::string finalFile = mjpegFile;
    const std::string mp4File = withMp4Extension(mjpegFile);
    const std::filesystem::path mp4Path = dir_ / mp4File;
    std::error_code ec;

    if (std::filesystem::exists(mjpegPath) &&
        convertToMp4(mjpegPath.string(), mp4Path.string(), fps) &&
        std::filesystem::exists(mp4Path) && std::filesystem::file_size(mp4Path, ec) > 0) {
        std::filesystem::remove(mjpegPath, ec);
        finalFile = mp4File;
    }

    const auto finalPath = dir_ / finalFile;
    const auto size = std::filesystem::file_size(finalPath, ec);
    const long long sizeBytes = ec ? 0 : static_cast<long long>(size);

    return repo_->create(name, finalFile, fps, frames, sizeBytes, durationMs);
}

std::filesystem::path CameraService::recordingPath(const std::string &file) const
{
    return dir_ / file;
}

}  // namespace o431
