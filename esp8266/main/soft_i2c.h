// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint32_t scl;
    uint32_t sda;
    uint32_t half_period;
    uint32_t stretch_timeout;
    uint8_t address;
} soft_i2c_t;

bool soft_i2c_configure(soft_i2c_t *bus, int scl, int sda, unsigned cpu_hz,
                        unsigned frequency, uint8_t address);
bool soft_i2c_write(void *context, const uint8_t *bytes, size_t length);
