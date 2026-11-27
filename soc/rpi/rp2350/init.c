/* SPDX-FileCopyrightText: 2026 Core Devices LLC */
/* SPDX-License-Identifier: Apache-2.0 */

#include <pbl/kernel/init.h>
#include <pbl/kernel/time.h>

// Nominal frequency of the ring oscillator at reset, until the clock driver sets up PLL_SYS
#define RP2350_ROSC_RESET_HZ 11000000U

void pbl_soc_early_init(void) {
  pbl_cycles_per_sec_set(RP2350_ROSC_RESET_HZ);
}
