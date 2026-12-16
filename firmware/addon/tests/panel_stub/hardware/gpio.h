/* Just enough of the SDK's gpio.h for panel.c on the host (test_panel.c): the pins' levels, recorded */
#pragma once
#include <stdbool.h>
#include <stdint.h>
typedef unsigned uint;
#define GPIO_FUNC_SPI 1
extern bool pin_level[32];
static inline void gpio_init(uint p) { (void)p; }
static inline void gpio_set_dir(uint p, bool out) { (void)p; (void)out; }
static inline void gpio_set_function(uint p, int f) { (void)p; (void)f; }
static inline void gpio_put(uint p, bool v) { pin_level[p] = v; }
