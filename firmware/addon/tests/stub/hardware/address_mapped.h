/* Just enough of the SDK's address_mapped.h for hardware/structs/qmi.h and xip_ctrl.h to compile on the host
 * (test_psram.c): the register types, and the base addresses (unused: psram_host.h points the hw pointers at RAM). */
#pragma once
#include <stdint.h>

typedef volatile uint32_t io_rw_32;
typedef const volatile uint32_t io_ro_32;
typedef volatile uint32_t io_wo_32;
#ifndef _u
#define _u(x) x##u
#endif
#define _REG_(x)
#define QMI_BASE 0
#define XIP_CTRL_BASE 0
#define static_assert _Static_assert
