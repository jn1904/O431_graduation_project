/*
 * AP3216C ambient light / proximity / IR sensor - minimal I2C driver.
 *
 * The chip is a plain register device (no device ID register):
 *   0x00 SYSTEM   mode control
 *   0x0A IR_DATA_L, 0x0B IR_DATA_H   (10-bit)
 *   0x0C ALS_DATA_L, 0x0D ALS_DATA_H (16-bit)
 *   0x0E PS_DATA_L, 0x0F PS_DATA_H   (10-bit)
 *
 * The bus is a Zephyr I2C controller (hardware I2C or "gpio-i2c" bit-bang),
 * so this driver does not care which one is used.
 */

#ifndef O431_AP3216_H_
#define O431_AP3216_H_

#include <stddef.h>
#include <stdint.h>

#include <zephyr/device.h>

namespace o431::ap3216 {

/* Default 7-bit I2C address of the AP3216C. */
constexpr uint8_t kDefaultAddr = 0x1E;

/* Register map. */
enum Reg : uint8_t {
    kRegSystem = 0x00,
    kRegIrLow = 0x0A,
    kRegIrHigh = 0x0B,
    kRegAlsLow = 0x0C,
    kRegAlsHigh = 0x0D,
    kRegPsLow = 0x0E,
    kRegPsHigh = 0x0F,
};

/* SYSTEM register (0x00) values. */
enum SystemMode : uint8_t {
    kModePowerDown = 0x00,
    kModeAls = 0x01,
    kModePsIr = 0x02,
    kModeAlsPsIr = 0x03,
    kModeReset = 0x04,
};

/* One measurement of all three channels. */
struct Sample {
    uint16_t als; /* ambient light, 16-bit */
    uint16_t ps;  /* proximity, 10-bit */
    uint16_t ir;  /* infrared, 10-bit */
};

/*
 * Minimal AP3216C driver bound to one I2C bus / address.
 *
 * Typical use:
 *     o431::ap3216::Driver sensor(i2c_dev, o431::ap3216::kDefaultAddr);
 *     if (sensor.init() == 0) { ... sensor.read(&sample); }
 */
class Driver {
public:
    Driver(const struct device *i2c, uint8_t addr = kDefaultAddr)
        : i2c_(i2c), addr_(addr)
    {
    }

    /* Reset the chip and start ALS + PS + IR conversions. */
    int init();

    int readAls(uint16_t *als);
    int readPs(uint16_t *ps);
    int readIr(uint16_t *ir);

    /* Read all three channels in a single burst (0x0A..0x0F). */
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

/* 用 devicetree 上的节点（DT_NODELABEL(ap3216c)）建一个实例 */
Driver &defaultSensor();

} /* namespace o431::ap3216 */

#endif /* O431_AP3216_H_ */
