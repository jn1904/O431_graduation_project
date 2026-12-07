#pragma once

#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>

namespace o431 {

// 设备->后端统一帧格式（视频/热成像/环境共用）：12 字节头 + 负载 + XOR 校验和。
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

// 旧固件裸 JPEG（0xFFD8 开头）与新魔数 0x4F 不混淆，可安全自动识别，兼容新旧格式。
inline bool isRawJpeg(std::string_view d)
{
    return d.size() >= 2 && (uint8_t)d[0] == 0xFF && (uint8_t)d[1] == 0xD8;
}

// 解析一帧；格式不对返回 nullopt，裸 JPEG 包装成 VideoJpeg、timestampMs=0。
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

// 组一帧，后端转发给浏览器时用同一套格式。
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
    uint8_t  buzzer;         /* 蜂鸣器实际输出 0/1（静音时为 0） */
    // reserved[0] 报警逻辑状态（不受静音影响）：0 正常/1 预警/2 报警，reserved[1..4] 保留。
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
