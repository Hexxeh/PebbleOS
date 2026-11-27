/* SPDX-FileCopyrightText: 2026 Core Devices LLC */
/* SPDX-License-Identifier: Apache-2.0 */

#pragma once

#include <stdint.h>

#include <pbl/device.h>
#include <pbl/drivers/clk.h>

/**
 * @defgroup drivers_watchdog_rp2350 RP2350 Watchdog
 * @ingroup drivers_watchdog
 * @brief Watchdog timer of the RP2350, behind the @ref drivers_watchdog functions.
 * @{
 */

/** @brief Watchdog device. */
struct pbl_watchdog_rp2350 {
  /** Device. */
  struct pbl_device dev;
  /** WATCHDOG registers. */
  uintptr_t base;
  /** PSM registers. */
  uintptr_t psm;
  /** 1 MHz tick clock, from PBL_CLK(). */
  struct pbl_clk clk;
};

/** @cond INTERNAL_HIDDEN */
int pbl_watchdog_rp2350_init(const struct pbl_device *dev);
/** @endcond */

/**
 * @brief Define the watchdog device.
 *
 * @param sym Symbol of the device.
 * @param _name Name.
 * @param _base WATCHDOG registers.
 * @param _psm PSM registers.
 * @param _clk 1 MHz tick clock, from PBL_CLK().
 */
#define PBL_WATCHDOG_RP2350_DEFINE(sym, _name, _base, _psm, _clk)                           \
  PBL_DEVICE_STATE_DEFINE(sym);                                                             \
  PBL_DEVICE_INSTANCE_DEV(sym, struct pbl_watchdog_rp2350) {                                \
    .dev = PBL_DEVICE_INIT(sym, _name, pbl_watchdog_rp2350_init, nullptr), .base = (_base), \
    .psm = (_psm), .clk = _clk,                                                             \
  }

/** @} */
