/* SPDX-FileCopyrightText: 2026 Core Devices LLC */
/* SPDX-License-Identifier: Apache-2.0 */

#include <stdint.h>

#include <pbl/devicetree.h>
#include <pbl/drivers/reset/rp2350.h>
#include <pbl/kernel/mmio.h>
#include <pbl/util/bits.h>
#include <pbl/util/misc.h>

#include <hardware/rp2350_reg.h>
#include <hardware/rp2350_resets.h>

static inline uintptr_t prv_base(const struct pbl_reset_controller *ctrl) {
  return PBL_CONTAINER_OF(ctrl, const struct pbl_reset_rp2350, ctrl)->base;
}

static int prv_reset_assert(const struct pbl_reset_controller *ctrl, uint32_t id) {
  pbl_writel(PBL_BIT(id), prv_base(ctrl) + RP2350_REG_ALIAS_SET + RP2350_RESETS_RESET_OFFSET);

  return 0;
}

static int prv_reset_deassert(const struct pbl_reset_controller *ctrl, uint32_t id) {
  uintptr_t base = prv_base(ctrl);
  uint32_t bit = PBL_BIT(id);

  pbl_writel(bit, base + RP2350_REG_ALIAS_CLR + RP2350_RESETS_RESET_OFFSET);
  while ((pbl_readl(base + RP2350_RESETS_RESET_DONE_OFFSET) & bit) == 0U) {
  }

  return 0;
}

const struct pbl_reset_controller_ops pbl_reset_rp2350_ops = {
  .assert = prv_reset_assert,
  .deassert = prv_reset_deassert,
};

#include PBL_DT_INSTANCES(raspberrypi_rp2350_resets)
