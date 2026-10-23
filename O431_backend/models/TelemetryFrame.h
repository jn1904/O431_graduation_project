#pragma once

#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>

namespace o431 {

/*
 * 设备 -> 后端 的统一帧格式（视频 / 热成像 / 环境数据共用）
 *
 * 偏移  长度  字段
 * 0     1     魔数 'O' (0x4F)
 * 1     1     版本 0x01
 * 2     1     类型   0x01=视频JPEG  0x02=热成像  0x03=环境
 * 3     1     标志（保留，填 0）
 * 4     2     会话ID u16 小端      —— 设备每次上电换一个
 * 6     4     时间戳 ms u32 小端   —— 设备单调时钟
 * 10    2     负载长度 u16 小端
 * 12    N     负载
 * 12+N  1     校验和（第 0..11+N 字节的 XOR）
 *
 * 为什么要有"会话ID"：设备的时间戳是开机计时，一重启就归零。
 * 没有它的话，后端缓冲里重启前的旧帧会和重启后的新帧按时间戳错配。
 *
 * 为什么统一格式：视频和热成像要在前端按时间戳配对融合，两边必须是
 * 同一套时间基准；以后再加传感器流也直接复用这套头。
 */
constexpr uint8_t kFrameMagic     = 0x4F;   /* 'O' */
constexpr uint8_t kFrameVersion   = 0x01;
constexpr size_t  kFrameHeaderLen = 12;
constexpr size_t  kFrameOverhead  = kFrameHeaderLen + 1;   /* 含末尾校验和 */

enum class FrameType : uint8_t {
    VideoJpeg = 0x01,
    Thermal   = 0x02,
    Env       = 0x03,
};

/* 热成像负载固定大小：32x24 个 int16（单位 0.01°C，行优先） */
constexpr int    kThermalCols  = 32;
constexpr int    kThermalRows  = 24;
constexpr size_t kThermalBytes = (size_t)kThermalCols * kThermalRows * 2;   /* 1536 */

struct ParsedFrame {
    FrameType        type{};
    uint8_t          flags       = 0;
    uint16_t         session     = 0;
    uint32_t         timestampMs = 0;   /* 0 表示这一帧没有时间戳（旧格式） */
    std::string_view payload{};
};

/* ---- 小端读写 ---- */

inline uint16_t rdU16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

inline uint32_t rdU32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

inline void wrU16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
}

inline void wrU32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
    p[2] = (uint8_t)((v >> 16) & 0xFF);
    p[3] = (uint8_t)((v >> 24) & 0xFF);
}

inline uint8_t frameChecksum(const uint8_t *p, size_t n)
{
    uint8_t x = 0;
    for (size_t i = 0; i < n; ++i) {
        x ^= p[i];
    }
    return x;
}

/*
 * 旧固件直接发裸 JPEG（0xFF 0xD8 开头），没有头也没有时间戳。
 * JPEG 的 0xFF 和新魔数 0x4F 不会混淆，所以可以安全地自动识别，
 * 后端同时兼容新旧两种格式（方便先升后端、再升设备）。
 */
inline bool isRawJpeg(std::string_view d)
{
    return d.size() >= 2 && (uint8_t)d[0] == 0xFF && (uint8_t)d[1] == 0xD8;
}

/*
 * 解析一帧。格式不对（魔数/长度/校验和任一不符）返回 nullopt。
 * 裸 JPEG 会被包装成 type=VideoJpeg、timestampMs=0 的帧。
 */
inline std::optional<ParsedFrame> parseFrame(std::string_view d)
{
    if (isRawJpeg(d)) {
        ParsedFrame f;
        f.type        = FrameType::VideoJpeg;
        f.session     = 0;
        f.timestampMs = 0;          /* 旧格式没有时间戳 */
        f.payload     = d;
        return f;
    }

    if (d.size() < kFrameOverhead) {
        return std::nullopt;
    }
    const uint8_t *p = reinterpret_cast<const uint8_t *>(d.data());
    if (p[0] != kFrameMagic || p[1] != kFrameVersion) {
        return std::nullopt;
    }

    const uint16_t plen = rdU16(p + 10);
    if (d.size() != kFrameHeaderLen + (size_t)plen + 1) {
        return std::nullopt;        /* 长度对不上 */
    }
    if (frameChecksum(p, kFrameHeaderLen + plen) != p[kFrameHeaderLen + plen]) {
        return std::nullopt;        /* 校验和错 */
    }

    ParsedFrame f;
    f.type        = static_cast<FrameType>(p[2]);
    f.flags       = p[3];
    f.session     = rdU16(p + 4);
    f.timestampMs = rdU32(p + 6);
    f.payload     = d.substr(kFrameHeaderLen, plen);
    return f;
}

/*
 * 组一帧。后端往浏览器转发时用同一套格式，前端只需要实现一个解析器。
 */
inline std::string buildFrame(FrameType type, uint8_t flags, uint16_t session,
                             uint32_t timestampMs, std::string_view payload)
{
    std::string out;
    out.resize(kFrameOverhead + payload.size());
    uint8_t *p = reinterpret_cast<uint8_t *>(out.data());

    p[0] = kFrameMagic;
    p[1] = kFrameVersion;
    p[2] = static_cast<uint8_t>(type);
    p[3] = flags;
    wrU16(p + 4, session);
    wrU32(p + 6, timestampMs);
    wrU16(p + 10, (uint16_t)payload.size());
    if (!payload.empty()) {
        std::memcpy(p + kFrameHeaderLen, payload.data(), payload.size());
    }
    p[kFrameHeaderLen + payload.size()] =
        frameChecksum(p, kFrameHeaderLen + payload.size());
    return out;
}

/* 环境数据负载（12 字节）与解析 */
#pragma pack(push, 1)
struct EnvPayload {
    int16_t  tempCenti;      /* 温度 x100 */
    uint16_t humidityCenti;  /* 湿度 x100 */
    uint16_t gasRaw;         /* MQ5 原始 ADC */
    uint8_t  buzzer;         /* 蜂鸣器状态 0/1 */
    uint8_t  reserved[5];
};
#pragma pack(pop)
static_assert(sizeof(EnvPayload) == 12, "EnvPayload 必须是 12 字节");

inline EnvPayload parseEnv(std::string_view p)
{
    EnvPayload e{};
    if (p.size() >= sizeof(EnvPayload)) {
        std::memcpy(&e, p.data(), sizeof(EnvPayload));
    }
    return e;
}

}  // namespace o431
