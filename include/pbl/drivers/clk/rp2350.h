/* SPDX-FileCopyrightText: 2026 Core Devices LLC */
/* SPDX-License-Identifier: Apache-2.0 */

#pragma once

#include <stdint.h>

#include <pbl/drivers/clk.h>
#include <pbl/drivers/reset.h>

/**
 * @defgroup drivers_clk_rp2350 RP2350
 * @ingroup drivers_clk
 * @brief @ref drivers_clk controller of the Raspberry Pi RP2350.
 * @{
 */

/** @cond INTERNAL_HIDDEN */
extern const struct pbl_clk_controller pbl_clk_rp2350;
/** @endcond */

/** @brief Clock controller. */
#define RP2350_CLOCKS (&pbl_clk_rp2350)

/**
 * @name Clocks
 *
 * Numbered as in dt-bindings/clock/raspberrypi,rp2350-clocks.h.
 * @{
 */
#define RP2350_CLK_ROSC     0
#define RP2350_CLK_XOSC     1
#define RP2350_CLK_PLL_SYS  2
#define RP2350_CLK_PLL_USB  3
#define RP2350_CLK_REF      4
#define RP2350_CLK_SYS      5
#define RP2350_CLK_PERI     6
#define RP2350_CLK_USB      7
#define RP2350_CLK_ADC      8
#define RP2350_CLK_TIMER0   9
#define RP2350_CLK_TIMER1   10
#define RP2350_CLK_WATCHDOG 11
/** @} */

/** @cond INTERNAL_HIDDEN */
#define PBL_CLK_RP2350_NUM_CLKS 12U
/** @endcond */

/** @brief RP2350 clock controller. */
struct pbl_clk_rp2350 {
  /** Clock controller. */
  struct pbl_clk_controller ctrl;
  /** CLOCKS registers. */
  uintptr_t clocks;
  /** XOSC registers. */
  uintptr_t xosc;
  /** PLL_SYS registers. */
  uintptr_t pll_sys;
  /** PLL_USB registers. */
  uintptr_t pll_usb;
  /** TICKS registers. */
  uintptr_t ticks;
  /** External XOSC crystal clock. */
  struct pbl_clk xosc_clk;
  /** PLL_SYS reset line. */
  struct pbl_reset rst_pll_sys;
  /** PLL_USB reset line. */
  struct pbl_reset rst_pll_usb;
  /** Assigned clocks, ending with an empty entry. */
  const struct pbl_clk_assigned *assigned;
};

/** @cond INTERNAL_HIDDEN */
extern const struct pbl_clk_controller_ops pbl_clk_rp2350_ops;
int pbl_clk_rp2350_init(const struct pbl_device *dev);
/** @endcond */

/**
 * @brief Define the RP2350 clock controller.
 *
 * @param sym Symbol of the controller.
 * @param _name Name.
 * @param _clocks CLOCKS registers.
 * @param _xosc XOSC registers.
 * @param _pll_sys PLL_SYS registers.
 * @param _pll_usb PLL_USB registers.
 * @param _ticks TICKS registers.
 * @param _xosc_clk External XOSC crystal clock, from PBL_CLK().
 * @param _rst_pll_sys PLL_SYS reset line, from PBL_RESET().
 * @param _rst_pll_usb PLL_USB reset line, from PBL_RESET().
 * @param ... Assigned clocks, from PBL_CLK_ASSIGNED().
 */
#define PBL_CLK_RP2350_DEFINE(sym, _name, _clocks, _xosc, _pll_sys, _pll_usb, _ticks, _xosc_clk, \
                              _rst_pll_sys, _rst_pll_usb, ...)                                   \
  PBL_CLK_CONTROLLER_STATE_DEFINE(sym, PBL_CLK_RP2350_NUM_CLKS);                                 \
  PBL_CLK_ASSIGNED_DEFINE(sym##_assigned, __VA_ARGS__);                                          \
  PBL_DEVICE_INSTANCE(sym, struct pbl_clk_rp2350, struct pbl_clk_controller, ctrl) {             \
    .ctrl =                                                                                      \
        PBL_CLK_CONTROLLER_INIT(sym, _name, pbl_clk_rp2350_init, nullptr, &pbl_clk_rp2350_ops),  \
    .clocks = (_clocks), .xosc = (_xosc), .pll_sys = (_pll_sys), .pll_usb = (_pll_usb),          \
    .ticks = (_ticks), .xosc_clk = _xosc_clk, .rst_pll_sys = _rst_pll_sys,                       \
    .rst_pll_usb = _rst_pll_usb, .assigned = sym##_assigned,                                     \
  }

/** @} */
