/*
 * 交叉校验：设备侧组帧（shared/telemetry/telemetry_frame.h）
 *        vs 后端解析（O431_backend/models/TelemetryFrame.h）
 *
 * 这是两端交互最容易错的地方——字节序、字段顺序、校验和范围。
 * 主机上跑一遍就能确认 F407 发出的帧后端一定能解析回来。
 *
 * 编译/运行（仓库根目录）：
 *   g++ -std=c++17 -Wall -Wextra -I shared/telemetry -I O431_backend/models \
 *       shared/telemetry/test_telemetry_frame.cc -o /tmp/tel_test && /tmp/tel_test
 */
#include <cassert>
#include <cstdio>
#include <cstring>

#include "telemetry_frame.h"

#include "TelemetryFrame.h" /* 后端权威解析器 */

namespace {

void testThermal()
{
	uint8_t payload[O431_THERMAL_BYTES];

	for (int i = 0; i < O431_THERMAL_PIXELS; ++i) {
		const int16_t v = static_cast<int16_t>(i * 7 - 300); /* 0.01 °C 定点 */
		payload[2 * i] = static_cast<uint8_t>(v >> 8);       /* 大端 */
		payload[2 * i + 1] = static_cast<uint8_t>(v & 0xFF);
	}

	uint8_t frame[O431_FRAME_OVERHEAD + O431_THERMAL_BYTES];
	const size_t n = o431_build_frame(frame, sizeof(frame), O431_FRAME_TYPE_THERMAL, 0,
					  0x1234, 98765u, payload, sizeof(payload));
	assert(n == sizeof(frame));

	const auto parsed = o431::parseFrame({reinterpret_cast<const char *>(frame), n});
	assert(parsed.has_value());
	assert(parsed->type == o431::FrameType::Thermal);
	assert(parsed->session == 0x1234);
	assert(parsed->timestampMs == 98765u);
	assert(parsed->payload.size() == sizeof(payload));
	assert(std::memcmp(parsed->payload.data(), payload, sizeof(payload)) == 0);

	/* 首像素按 0.01 °C 大端解析回来 */
	const uint8_t *p0 = reinterpret_cast<const uint8_t *>(parsed->payload.data());
	const int16_t first = static_cast<int16_t>((uint16_t)((p0[0] << 8) | p0[1]));
	assert(first == -300);
}

void testEnv()
{
	o431_env_payload_t env{};
	env.temp_centi = 2640;      /* 26.40 °C */
	env.humidity_centi = 5800;  /* 58.00 %RH */
	env.gas_raw = 123;
	env.buzzer = 1;

	uint8_t frame[O431_FRAME_OVERHEAD + O431_ENV_BYTES];
	const size_t n = o431_build_frame(frame, sizeof(frame), O431_FRAME_TYPE_ENV, 0, 7, 1000u,
					  &env, sizeof(env));
	assert(n == sizeof(frame));

	const auto parsed = o431::parseFrame({reinterpret_cast<const char *>(frame), n});
	assert(parsed.has_value());
	assert(parsed->type == o431::FrameType::Env);

	const auto back = o431::parseEnv(parsed->payload);
	assert(back.tempCenti == 2640);
	assert(back.humidityCenti == 5800);
	assert(back.gasRaw == 123);
	assert(back.buzzer == 1);
}

void testScan()
{
	uint8_t payload[O431_THERMAL_BYTES];
	std::memset(payload, 0x00, sizeof(payload));
	uint8_t frame[O431_FRAME_OVERHEAD + O431_THERMAL_BYTES];
	const size_t n = o431_build_frame(frame, sizeof(frame), O431_FRAME_TYPE_THERMAL, 0, 1, 42u,
					  payload, sizeof(payload));
	assert(n == sizeof(frame));

	/* 前面有垃圾字节：逐字节丢，直到对齐 */
	uint8_t buf[2 + sizeof(frame)];
	buf[0] = 0x00;
	buf[1] = 0xFF;
	std::memcpy(buf + 2, frame, sizeof(frame));
	assert(o431_frame_scan(buf, sizeof(buf)) < 0);
	assert(o431_frame_scan(buf + 1, sizeof(buf) - 1) < 0);
	assert(o431_frame_scan(buf + 2, sizeof(frame)) == static_cast<int>(sizeof(frame)));

	/* 数据不完整 */
	assert(o431_frame_scan(frame, 5) == 0);

	/* 校验和错 */
	uint8_t bad[sizeof(frame)];
	std::memcpy(bad, frame, sizeof(bad));
	bad[sizeof(bad) - 1] ^= 0xFF;
	assert(o431_frame_scan(bad, sizeof(bad)) < 0);

	/* 版本号错 */
	uint8_t badver[sizeof(frame)];
	std::memcpy(badver, frame, sizeof(badver));
	badver[1] = 0x02;
	assert(o431_frame_scan(badver, sizeof(badver)) < 0);
}

} /* namespace */

int main()
{
	testThermal();
	testEnv();
	testScan();
	std::printf("telemetry_frame_test: OK\n");
	return 0;
}
