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

int Driver::init()
{
    /* Software reset: 0x04 is the reset command of the SYSTEM register. */
    int ret = writeReg(kRegSystem, kModeReset);
    if (ret != 0) {
        return ret;
    }
    k_msleep(100);

    /* Enable ALS, PS and IR measurements. */
    ret = writeReg(kRegSystem, kModeAlsPsIr);
    if (ret != 0) {
        return ret;
    }
    k_msleep(100);

    return 0;
}

int Driver::readAls(uint16_t *als)
{
    uint8_t buf[2];

    int ret = readRegs(kRegAlsLow, buf, sizeof(buf));
    if (ret == 0) {
        *als = static_cast<uint16_t>((buf[1] << 8) | buf[0]);
    }
    return ret;
}

int Driver::readPs(uint16_t *ps)
{
    uint8_t buf[2];

    int ret = readRegs(kRegPsLow, buf, sizeof(buf));
    if (ret == 0) {
        /* 10-bit value: high byte bits[5:0] = bits[9:4],
         * low byte bits[3:0] = bits[3:0].
         */
        *ps = static_cast<uint16_t>(((buf[1] & 0x3F) << 4) | (buf[0] & 0x0F));
    }
    return ret;
}

int Driver::readIr(uint16_t *ir)
{
    uint8_t buf[2];

    int ret = readRegs(kRegIrLow, buf, sizeof(buf));
    if (ret == 0) {
        /* 10-bit value: high byte bits[1:0] = bits[9:8],
         * low byte bits[7:0] = bits[7:0].
         */
        *ir = static_cast<uint16_t>(((buf[1] & 0x03) << 8) | buf[0]);
    }
    return ret;
}

int Driver::read(Sample *sample)
{
    /* IR (0x0A/0x0B), ALS (0x0C/0x0D) and PS (0x0E/0x0F) are contiguous,
     * so a single burst read covers all three channels.
     */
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

} /* namespace o431::ap3216 */
