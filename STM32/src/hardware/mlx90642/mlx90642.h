/*
 * Melexis MLX90642 32x24 红外热阵列驱动（768 像素，TO39 封装）。
 *
 * 硬件连接（见 boards/skystar_stm32f407vet6.overlay）：
 *   总线 : 硬件 I2C1（PB6 = SCL，PB7 = SDA），400 kHz
 *   地址 : 7 位可编程，出厂默认 0x66；EEPROM 0x11FE 写成 0x00 时改响应 0x33
 *          （注意：0x33 是上一代 MLX90640 的固定地址，引脚文档沿用旧值，
 *           本驱动两个都探，先 0x66 后 0x33）
 *   供电 : 3.3V，典型 28 mA
 *
 * 协议要点（数据手册 Rev 003）：
 *   - 内存按 16 位字寻址，地址 16 位、高字节在前；读用「写地址 + 重复起始 + 块读」，
 *     数据也是高字节在前（§3.1.4.1.7/1.8）。
 *   - 连续模式下器件按刷新率自动出帧（默认 8 Hz），帧数据放在 RAM 里。
 *   - 读数据要从数组首地址 0x342C 开始 —— 只有这样才会自动清 READY 标志（§4.3）。
 *   - 一帧 768 字：To 在 0x342C..0x3A2A，单位 1/50 °C，二补码（§3.1.5.3）。
 *
 * 温度换算：
 *   To      = RAM[0x342C + i] / 50   °C     （i = row*32 + col，Pix(row+1, col+1)）
 *   Tsensor = RAM[0x3A2C]     / 100  °C     （芯片自身温度，不是环境温度）
 *   未就绪时读到的哨兵值 = 0xCAA6 = -273.16 °C
 *
 * 与后端约定对齐：后端（O431_backend/models/TelemetryFrame.h）的热成像负载是
 * 「32x24 个 int16，单位 0.01°C，行优先，小端」。这里的原始值是 1/50°C，
 * 乘 2 就是 0.01°C 定点，用 hundredths() / copyHundredths() 直接取。
 *
 * READY 标志的位号在数据手册里是以彩色位图给出的（Table 24，PDF 里没有以文本
 * 形式给出位号），所以本驱动在 init() 里**实测标定**：读一次 flags、从 0x342C
 * 读一个字（会清 READY）、再读一次 flags，哪个位从 1 变 0 就是 READY。
 * 标不出来就退化成用进度条（0x3C10，0..100%，语义明确）判断。
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef O431_MLX90642_H_
#define O431_MLX90642_H_

#include <stddef.h>
#include <stdint.h>

#include <zephyr/device.h>
#include <zephyr/kernel.h>

namespace o431::mlx90642 {

/* 阵列几何：Pix(i,j)，i = 行 1..24，j = 列 1..32，行优先存放 */
constexpr uint8_t kWidth = 32;
constexpr uint8_t kHeight = 24;
constexpr size_t kPixelCount = static_cast<size_t>(kWidth) * kHeight; /* 768 */

/* 从机地址 */
constexpr uint8_t kDefaultAddress = 0x66;
constexpr uint8_t kAlternateAddress = 0x33;

/* 原始值换算系数（见文件头） */
constexpr float kObjectTempPerLsb = 1.0f / 50.0f;  /* To: raw / 50  °C */
constexpr float kSensorTempPerLsb = 1.0f / 100.0f; /* Ts: raw / 100 °C */

/* 未就绪哨兵值 -273.16 °C */
constexpr int16_t kInvalidRaw = static_cast<int16_t>(0xCAA6);

/* 内存 / 寄存器地址（数据手册 Table 11、12、13、19） */
enum Address : uint16_t {
	kRegCommand = 0x0180,        /* 0x0001=强制启动/同步 0x0006=复位 0x0007=睡眠 */
	kRamBackgroundTemp = 0x2E1C, /* 背景温度回读（写入用 0xEEEE） */
	kRamRawIr = 0x2E2A,          /* 768 字 IR 原始数据 */
	kRamObjectTemp = 0x342C,     /* 768 字 To，1/50 °C */
	kRamSensorTemp = 0x3A2C,     /* 芯片温度，1/100 °C */
	kRamProgress = 0x3C10,       /* 转换进度 0..100 % */
	kRamFlags = 0x3C14,          /* BUSY / READY / FRAME update 标志 */
	kEepromRefreshRate = 0x11F0, /* bits 0..2：010=2Hz 011=4Hz 100=8Hz 101=16Hz */
	kEepromEmissivity = 0x11F2,  /* 二补码，默认 0x4000 表示 1.0 */
	kEepromAppConfig = 0x11F4,   /* bit8=归一化输出 bit11=步进模式 */
	kEepromSlaveAddress = 0x11FE,/* bits 0..6，默认 0x66 */
	kEepromBackgroundTemp = 0xEEEE,
	kFlashFwVersion = 0xFFF8,    /* MSB=主版本；0xFFFA：MSB=补丁，LSB=次版本 */
};

/* 0x0180 命令字 */
constexpr uint16_t kCmdForceStart = 0x0001;
constexpr uint16_t kCmdReset = 0x0006;
constexpr uint16_t kCmdSleep = 0x0007;

/* 配置命令的操作码：写 [0x3A2E][配置地址][值] 到器件 */
constexpr uint16_t kOpcodeConfig = 0x3A2E;

/* 唤醒：单字节操作码，无地址无数据 */
constexpr uint8_t kOpcodeWakeUp = 0x57;

/* 刷新率（EEPROM 0x11F0 bits 0..2） */
enum class RefreshRate : uint16_t {
	k2Hz = 0b010,
	k4Hz = 0b011,
	k8Hz = 0b100,
	k16Hz = 0b101,
};

/* 固件版本 */
struct FwVersion {
	uint8_t major;
	uint8_t minor;
	uint8_t patch;
};

/* 一帧 To 数据。按传感器原样保存大端字节，避免多一份缓冲。 */
struct Frame {
	uint8_t raw[kPixelCount * 2];

	/* 第 i 个像素（行优先）的原始值，单位 1/50 °C，二补码 */
	int16_t rawValue(size_t index) const
	{
		return static_cast<int16_t>((static_cast<uint16_t>(raw[index * 2]) << 8) |
					    raw[index * 2 + 1]);
	}

	/* 原始值 -> 0.01 °C 定点（给后端的线上格式用） */
	static int16_t hundredths(int16_t raw_value)
	{
		return static_cast<int16_t>(raw_value * 2);
	}

	int16_t hundredths(size_t index) const
	{
		return hundredths(rawValue(index));
	}

	/* 摄氏度 */
	float temperature(size_t index) const
	{
		return static_cast<float>(rawValue(index)) * kObjectTempPerLsb;
	}

	float temperature(uint8_t row, uint8_t col) const
	{
		return temperature(static_cast<size_t>(row) * kWidth + col);
	}

	/* 未就绪哨兵 */
	bool valid(size_t index) const
	{
		return rawValue(index) != kInvalidRaw;
	}

	/* 把整帧转成后端约定的 0.01°C 定点数组（out 至少 kPixelCount 个 int16） */
	void copyHundredths(int16_t *out) const;

	struct Stats {
		float min_c;
		float max_c;
		float avg_c;
		uint16_t valid_pixels;
	};

	/* 统计（跳过未就绪哨兵值；全无效时 valid_pixels = 0） */
	Stats stats() const;
};

class Driver {
public:
	/* READY 位未标定出来的标记 */
	static constexpr uint8_t kUnknownBit = 0xFF;

	Driver(const struct device *i2c, uint8_t address = kDefaultAddress)
		: i2c_(i2c), address_(address)
	{
	}

	/* 探测器件（必要时换用 0x33）、读固件版本与刷新率、标定 READY 位 */
	int init();

	int readFwVersion(FwVersion *version) const;
	int readRefreshRate(RefreshRate *rate) const;
	int setRefreshRate(RefreshRate rate) const;

	/* 状态字 0x3C14 原始值 */
	int readFlags(uint16_t *flags) const;
	/* 转换进度 0..100 %（0x3C10） */
	int readProgress(uint8_t *percent) const;

	/* 芯片温度（0x3A2C，1/100 °C） */
	int readSensorTemp(float *celsius) const;

	/* 单个像素的 To（只读 2 字节，不读整帧） */
	int readPixelTemp(uint8_t row, uint8_t col, float *celsius) const;

	/* 读整帧 To（1536 字节，从 0x342C 开始 —— 同时会清 READY） */
	int readFrame(Frame *frame) const;

	/* 读整帧 IR 原始数据（0x2E2A，768 x uint16，按传感器字节序转好） */
	int readRawFrame(uint16_t *raw) const;

	/* 等一帧新数据：有 READY 位就用它，否则退化成等进度条到 100% */
	int waitForFrame(k_timeout_t timeout) const;

	int forceStart() const;
	int sleep() const;
	int wake() const;
	int reset() const;

	int setEmissivity(uint16_t raw) const;
	int setBackgroundTemperature(float celsius) const;

	/* 标定出来的 READY 位号，kUnknownBit 表示没标出来 */
	uint8_t readyBit() const
	{
		return ready_bit_;
	}

	const struct device *i2c() const
	{
		return i2c_;
	}
	uint8_t address() const
	{
		return address_;
	}

private:
	int writeReg16(uint16_t address, uint16_t value) const;
	int readReg16(uint16_t address, uint16_t *value) const;
	int readBlock(uint16_t address, void *buf, size_t bytes) const;
	int writeConfig(uint16_t config_address, uint16_t value) const;
	void calibrateReadyBit();

	const struct device *i2c_;
	uint8_t address_;
	uint8_t ready_bit_;
};

/* 用 devicetree 上的节点（DT_NODELABEL(mlx90642)）建一个实例 */
Driver &defaultSensor();

} /* namespace o431::mlx90642 */

#endif /* O431_MLX90642_H_ */
