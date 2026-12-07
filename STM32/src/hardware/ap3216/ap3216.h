// AP3216C 环境光/接近/红外传感器最小 I2C 驱动（纯寄存器器件，无设备 ID）
// SPDX-License-Identifier: Apache-2.0

#ifndef O431_AP3216_H_
#define O431_AP3216_H_

#include <stddef.h>
#include <stdint.h>

#include <zephyr/device.h>

namespace o431::ap3216 {

// 默认 7 位 I2C 地址
constexpr uint8_t kDefaultAddr = 0x1E;

// 寄存器表
enum Reg : uint8_t {
    kRegSystem = 0x00,
    kRegIrLow = 0x0A,
    kRegIrHigh = 0x0B,
    kRegAlsLow = 0x0C,
    kRegAlsHigh = 0x0D,
    kRegPsLow = 0x0E,
    kRegPsHigh = 0x0F,
};

// SYSTEM 寄存器（0x00）取值
enum SystemMode : uint8_t {
    kModePowerDown = 0x00,
    kModeAls = 0x01,
    kModePsIr = 0x02,
    kModeAlsPsIr = 0x03,
    kModeReset = 0x04,
};

// 三通道一次采样结果
struct Sample {
    uint16_t als; // 环境光，16 位
    uint16_t ps;  // 接近，10 位
    uint16_t ir;  // 红外，10 位
};

// 绑定一条 I2C 总线 + 地址的最小驱动
class Driver {
public:
    Driver(const struct device *i2c, uint8_t addr = kDefaultAddr)
        : i2c_(i2c), addr_(addr)
    {
    }

    // 复位芯片并启动 ALS + PS + IR 转换
    int init();

    int readAls(uint16_t *als);
    int readPs(uint16_t *ps);
    int readIr(uint16_t *ir);

    // 一次 burst 读三个通道（0x0A..0x0F）
    int read(Sample *sample);

    const struct device *i2c() const
    {
        return i2c_;
    }
    uint8_t address() const
    {
        return addr_;
    }

private:
    int writeReg(uint8_t reg, uint8_t value);
    int readRegs(uint8_t reg, uint8_t *buf, size_t len) const;

    const struct device *i2c_;
    uint8_t addr_;
};

// 用 devicetree 上的节点（DT_NODELABEL(ap3216c)）建一个实例
Driver &defaultSensor();

} // namespace o431::ap3216

#endif // O431_AP3216_H_
