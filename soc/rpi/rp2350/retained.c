/* SPDX-FileCopyrightText: 2026 Core Devices LLC */
/* SPDX-License-Identifier: Apache-2.0 */

#include <stdint.h>

#include <pbl/kernel/assert.h>
#include <pbl/kernel/mmio.h>
#include <pbl/system/rtc_registers.h>

#include <hardware/rp2350_powman.h>

void retained_write(uint8_t id, uint32_t value) {
  PBL_ASSERTN(id < RP2350_POWMAN_SCRATCH_COUNT);
  pbl_writel(value, RP2350_POWMAN_BASE + RP2350_POWMAN_SCRATCH_OFFSET(id));
}

uint32_t retained_read(uint8_t id) {
  PBL_ASSERTN(id < RP2350_POWMAN_SCRATCH_COUNT);
  return pbl_readl(RP2350_POWMAN_BASE + RP2350_POWMAN_SCRATCH_OFFSET(id));
}
