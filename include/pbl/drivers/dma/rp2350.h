/* SPDX-FileCopyrightText: 2026 Core Devices LLC */
/* SPDX-License-Identifier: Apache-2.0 */

#pragma once

#include <pbl/drivers/dma.h>
#include <pbl/drivers/reset.h>
#include <pbl/kernel/irq.h>

/**
 * @defgroup drivers_dma_rp2350 RP2350 DMA
 * @ingroup drivers_dma
 * @brief @ref drivers_dma controller of the Raspberry Pi RP2350.
 *
 * Sixteen independent DMA channels routed through @c DMA_IRQ_0. The configuration of a channel
 * is its priority, @c RP2350_DMA_PRIO_*.
 * @{
 */

/**
 * @name Channel configuration
 * @{
 */
/** @cond INTERNAL_HIDDEN */
#define RP2350_DMA_PRIO_MSK 0x1U
/** @endcond */
/** Normal scheduling priority. */
#define RP2350_DMA_PRIO_NORMAL 0U
/** High scheduling priority. */
#define RP2350_DMA_PRIO_HIGH 1U
/** @} */

/** @brief Number of channels. */
#define PBL_DMA_RP2350_NUM_CHANNELS 16U

/** @brief RP2350 DMA controller. */
struct pbl_dma_rp2350 {
  /** DMA controller. */
  struct pbl_dma_controller ctrl;
  /** Registers. */
  uintptr_t base;
  /** Interrupt line (DMA_IRQ_0). */
  pbl_irq_t irq;
  /** Reset line. */
  struct pbl_reset rst;
};

/** @cond INTERNAL_HIDDEN */
extern const struct pbl_dma_controller_ops pbl_dma_rp2350_ops;
int pbl_dma_rp2350_init(const struct pbl_device *dev);
void pbl_dma_rp2350_irq_handler(const struct pbl_dma_rp2350 *dma);
/** @endcond */

/**
 * @brief Define an RP2350 DMA controller.
 *
 * @param sym Symbol of the controller.
 * @param _name Name.
 * @param _base Register base address.
 * @param _irq Interrupt line (DMA_IRQ_0).
 * @param _rst Reset line, from PBL_RESET().
 */
#define PBL_DMA_RP2350_DEFINE(sym, _name, _base, _irq, _rst)                                    \
  PBL_DMA_CONTROLLER_STATE_DEFINE(sym, PBL_DMA_RP2350_NUM_CHANNELS);                            \
  PBL_DEVICE_INSTANCE(sym, struct pbl_dma_rp2350, struct pbl_dma_controller, ctrl){             \
    .ctrl =                                                                                     \
        PBL_DMA_CONTROLLER_INIT(sym, _name, pbl_dma_rp2350_init, nullptr, &pbl_dma_rp2350_ops), \
    .base = (_base),                                                                            \
    .irq = (_irq),                                                                              \
    .rst = _rst,                                                                                \
  };                                                                                            \
  PBL_IRQ_CONNECT_NUM(_irq, CONFIG_DMA_RP2350_IRQ_PRIO, pbl_dma_rp2350_irq_handler, &sym##_inst, 0)

/** @} */
