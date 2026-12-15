/* The hardware psram.c reaches, as plain memory and a model of the APS6404L, for test_psram.c. */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "hardware/regs/qmi.h"
#include "hardware/regs/xip.h"
#include "hardware/structs/qmi.h"
#include "hardware/structs/xip_ctrl.h"

#define PIN_PSRAM_CS 8
#define GPIO_FUNC_XIP_CS1 9u
#define GPIO_FUNC_NULL 0x1fu

/* the registers: plain memory (direct_csr reads as never busy and TX empty), the chip: the model in test_psram.c */
extern qmi_hw_t host_qmi;
extern xip_ctrl_hw_t host_xip;
#undef qmi_hw
#undef xip_ctrl_hw
#define qmi_hw (&host_qmi)
#define xip_ctrl_hw (&host_xip)

extern unsigned host_gpio_func[48];
static inline void gpio_set_function(unsigned pin, unsigned f) { host_gpio_func[pin] = f; }

extern uint32_t host_sys_hz;
extern uint8_t *host_window;
extern unsigned host_power_up_waits, host_cache_cleans, host_cache_invalidates;
extern unsigned host_irq_depth, host_irq_saves;
static inline uint32_t save_and_disable_interrupts(void) { host_irq_depth++; host_irq_saves++; return 1; }
static inline void restore_interrupts(uint32_t s) { (void)s; host_irq_depth--; }

void host_tx(uint32_t v);                  /* the model: a word written to direct_tx */
uint32_t host_rx(void);                    /* ... what direct_rx then reads */

#define PSRAM_TX(v) host_tx(v)
#define PSRAM_RX() host_rx()
#define PSRAM_RAM_FN(x) x
#define PSRAM_WAIT_POWER_UP() host_power_up_waits++
#define PSRAM_SYS_HZ() host_sys_hz
#define PSRAM_CACHED() host_window
#define PSRAM_UNCACHED() host_window
#define PSRAM_CACHE_CLEAN() host_cache_cleans++
#define PSRAM_CACHE_INVALIDATE() host_cache_invalidates++
#define PSRAM_NOW_US() 0u
void host_cs(bool on);
#define PSRAM_CS_TRACE(on) host_cs(on)
#define PSRAM_TX_WAIT() ((void)0)   /* (plain memory: the status bits don't change by themselves) */
