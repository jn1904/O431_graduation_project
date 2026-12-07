#include <ap3216.h>

#include <zephyr/devicetree.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/kernel.h>

namespace o431::ap3216 {

int Driver::writeReg(uint8_t reg, uint8_t value)
{
    return i2c_reg_write_byte(i2c_, addr_, reg, value);
}

int Driver::readRegs(uint8_t reg, uint8_t *buf, size_t len) const
{
    return i2c_burst_read(i2c_, addr_, reg, buf, len);
}

// 复位芯片（0x04）再启动三通道测量
int Driver::init()
{
    int ret = writeReg(kRegSystem, kModeReset);
    if (ret != 0) {
        return ret;
    }
    k_msleep(100);

    ret = writeReg(kRegSystem, kModeAlsPsIr);
    if (ret != 0) {
        return ret;
    }
    k_msleep(100);

    return 0;
}

// 读环境光（16 位）
int Driver::readAls(uint16_t *als)
{
    uint8_t buf[2];

    int ret = readRegs(kRegAlsLow, buf, sizeof(buf));
    if (ret == 0) {
        *als = static_cast<uint16_t>((buf[1] << 8) | buf[0]);
    }
    return ret;
}

// 读接近值（10 位）
int Driver::readPs(uint16_t *ps)
{
    uint8_t buf[2];

    int ret = readRegs(kRegPsLow, buf, sizeof(buf));
    if (ret == 0) {
        // 10 位：高字节低 6 位为 bit9..4，低字节低 4 位为 bit3..0
        *ps = static_cast<uint16_t>(((buf[1] & 0x3F) << 4) | (buf[0] & 0x0F));
    }
    return ret;
}

// 读红外值（10 位）
int Driver::readIr(uint16_t *ir)
{
    uint8_t buf[2];

    int ret = readRegs(kRegIrLow, buf, sizeof(buf));
    if (ret == 0) {
        // 10 位：高字节低 2 位为 bit9..8，低字节为 bit7..0
        *ir = static_cast<uint16_t>(((buf[1] & 0x03) << 8) | buf[0]);
    }
    return ret;
}

// 一次 burst 读 IR/ALS/PS 三个通道（0x0A..0x0F 连续）
int Driver::read(Sample *sample)
{
    uint8_t buf[6];

    int ret = readRegs(kRegIrLow, buf, sizeof(buf));
    if (ret == 0) {
        sample->ir = static_cast<uint16_t>(((buf[1] & 0x03) << 8) | buf[0]);
        sample->als = static_cast<uint16_t>((buf[3] << 8) | buf[2]);
        sample->ps = static_cast<uint16_t>(((buf[5] & 0x3F) << 4) | (buf[4] & 0x0F));
    }
    return ret;
}

Driver &defaultSensor()
{
    static Driver sensor(DEVICE_DT_GET(DT_BUS(DT_NODELABEL(ap3216c))));

    return sensor;
}

} // namespace o431::ap3216
