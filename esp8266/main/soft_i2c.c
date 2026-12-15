// SPDX-License-Identifier: AGPL-3.0-only
#include "soft_i2c.h"

#include "driver/gpio.h"
#include "esp8266/gpio_register.h"

static inline uint32_t cycles(void)
{
    uint32_t count;
    __asm__ volatile ("rsr.ccount %0" : "=a"(count));
    return count;
}

static inline void pause_for(uint32_t start, uint32_t period)
{
    while ((uint32_t)(cycles() - start) < period) {}
}

static inline void release(uint32_t pins)
{
    GPIO_REG_WRITE(GPIO_OUT_W1TS_ADDRESS, pins);
}

static inline void pull_low(uint32_t pins)
{
    GPIO_REG_WRITE(GPIO_OUT_W1TC_ADDRESS, pins);
}

static bool raise_clock(const soft_i2c_t *bus)
{
    release(bus->scl);
    const uint32_t start = cycles();
    while (!(GPIO_REG_READ(GPIO_IN_ADDRESS) & bus->scl)) {
        if ((uint32_t)(cycles() - start) >= bus->stretch_timeout) return false;
    }
    return true;
}

static bool send_byte(const soft_i2c_t *bus, uint8_t value)
{
    for (uint8_t bit = 0x80; bit != 0; bit >>= 1) {
        uint32_t start = cycles();
        if (value & bit) release(bus->sda);
        else pull_low(bus->sda);
        pause_for(start, bus->half_period);
        if (!raise_clock(bus)) return false;
        pause_for(cycles(), bus->half_period);
        pull_low(bus->scl);
    }
    release(bus->sda);
    pause_for(cycles(), bus->half_period);
    if (!raise_clock(bus)) return false;
    const bool ack = !(GPIO_REG_READ(GPIO_IN_ADDRESS) & bus->sda);
    pause_for(cycles(), bus->half_period);
    pull_low(bus->scl);
    return ack;
}

bool soft_i2c_configure(soft_i2c_t *bus, int scl, int sda, unsigned cpu_hz,
                       unsigned frequency, uint8_t address)
{
    *bus = (soft_i2c_t){
        .scl = 1u << scl, .sda = 1u << sda,
        .half_period = cpu_hz / (2u * frequency),
        .stretch_timeout = cpu_hz / 1000u,
        .address = address,
    };
    release(bus->sda | bus->scl);
    gpio_config_t pins = {
        .pin_bit_mask = bus->sda | bus->scl,
        .mode = (gpio_mode_t)(GPIO_MODE_DEF_INPUT | GPIO_MODE_OUTPUT_OD),
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    return gpio_config(&pins) == ESP_OK;
}

bool soft_i2c_write(void *context, const uint8_t *bytes, size_t length)
{
    soft_i2c_t *bus = context;
    release(bus->sda);
    if (!raise_clock(bus)) return false;
    pause_for(cycles(), bus->half_period);
    pull_low(bus->sda);
    pause_for(cycles(), bus->half_period);
    pull_low(bus->scl);
    bool ok = send_byte(bus, bus->address << 1);
    for (size_t i = 0; ok && i < length; ++i) ok = send_byte(bus, bytes[i]);
    pull_low(bus->scl | bus->sda);
    pause_for(cycles(), bus->half_period);
    bool clock_ready = raise_clock(bus);
    pause_for(cycles(), bus->half_period);
    release(bus->sda);
    return ok && clock_ready;
}
