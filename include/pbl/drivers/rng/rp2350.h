/* SPDX-FileCopyrightText: 2026 Core Devices LLC */
/* SPDX-License-Identifier: Apache-2.0 */

#pragma once

#include <stdint.h>

#include <pbl/device.h>
#include <pbl/drivers/reset.h>

/**
 * @defgroup drivers_rng_rp2350 RP2350 TRNG
 * @ingroup drivers_rng
 * @brief True random number generator of the RP2350, behind rng_rand().
 * @{
 */

/** @brief TRNG. */
struct pbl_rng_rp2350 {
  /** Device. */
  struct pbl_device dev;
  /** Registers. */
  uintptr_t base;
  /** Reset line. */
  struct pbl_reset rst;
};

/** @cond INTERNAL_HIDDEN */
int pbl_rng_rp2350_init(const struct pbl_device *dev);
/** @endcond */

/**
 * @brief Define the TRNG.
 *
 * @param sym Symbol of the device.
 * @param _name Name.
 * @param _base Registers.
 * @param _rst Reset line, from PBL_RESET().
 */
#define PBL_RNG_RP2350_DEFINE(sym, _name, _base, _rst)                                 \
  PBL_DEVICE_STATE_DEFINE(sym);                                                        \
  PBL_DEVICE_INSTANCE_DEV(sym, struct pbl_rng_rp2350) {                                \
    .dev = PBL_DEVICE_INIT(sym, _name, pbl_rng_rp2350_init, nullptr), .base = (_base), \
    .rst = _rst,                                                                       \
  }

/** @} */
