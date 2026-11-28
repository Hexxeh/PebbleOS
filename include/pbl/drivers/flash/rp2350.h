/* SPDX-FileCopyrightText: 2026 Core Devices LLC */
/* SPDX-License-Identifier: Apache-2.0 */

#pragma once

#include <stdint.h>

#include <pbl/drivers/flash.h>
#include <pbl/util/units.h>

/**
 * @defgroup drivers_flash_rp2350 RP2350 XIP flash
 * @ingroup drivers_flash
 * @brief @ref drivers_flash driver for RP2350 XIP QSPI NOR flash via the Boot ROM.
 * @{
 */

/** @brief RP2350 XIP QSPI flash. */
struct pbl_flash_rp2350 {
  /** Flash. */
  struct pbl_flash flash;
  /** XIP mapped base address. */
  uintptr_t mem;
};

/** @cond INTERNAL_HIDDEN */
extern const struct pbl_flash_ops pbl_flash_rp2350_ops;
/** @endcond */

/**
 * @brief Define an RP2350 XIP QSPI flash.
 *
 * @param sym Symbol of the flash.
 * @param _name Name.
 * @param _mem XIP mapped base address.
 * @param _size Flash size, in bytes.
 */
#define PBL_FLASH_RP2350_DEFINE(sym, _name, _mem, _size)                                          \
  PBL_FLASH_STATE_DEFINE(sym);                                                                    \
  static const struct pbl_flash_geometry sym##_geometry = {                                       \
    .size = (_size),                                                                              \
    .page_size = 256U,                                                                            \
    .write_size = 0U,                                                                             \
    .flags = 0U,                                                                                  \
    .sector_size = PBL_KIB(64),                                                                   \
    .subsector_size = PBL_KIB(4),                                                                 \
    .sector_erase_ms = 200U,                                                                      \
    .subsector_erase_ms = 50U,                                                                    \
  };                                                                                              \
  PBL_DEVICE_INSTANCE(sym, struct pbl_flash_rp2350, struct pbl_flash, flash) {                    \
    .flash = PBL_FLASH_INIT(sym, _name, nullptr, &pbl_flash_rp2350_ops, &sym##_geometry, nullptr, \
                            nullptr),                                                             \
    .mem = (_mem),                                                                                \
  }

/** @} */
