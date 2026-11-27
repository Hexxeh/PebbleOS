/* SPDX-FileCopyrightText: 2026 Core Devices LLC */
/* SPDX-License-Identifier: Apache-2.0 */

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>

#include <pbl/devicetree.h>
#include <pbl/drivers/clk/rp2350.h>
#include <pbl/kernel/delay.h>
#include <pbl/kernel/mmio.h>
#include <pbl/kernel/time.h>
#include <pbl/util/bits.h>
#include <pbl/util/math.h>
#include <pbl/util/misc.h>
#include <pbl/util/units.h>

#include <hardware/rp2350_clocks.h>
#include <hardware/rp2350_pll.h>
#include <hardware/rp2350_reg.h>
#include <hardware/rp2350_ticks.h>
#include <hardware/rp2350_xosc.h>

#define MHZ(n) ((uint64_t)(n) * 1000000ULL * PBL_MILLIHZ_PER_HZ)

#define ROSC_DEFAULT_MHZ MHZ(11)
#define TICK_RATE_HZ     1000000U
#define TICK_RATE_MHZ    MHZ(1)

#define XOSC_TIMEOUT_US 100000U
#define PLL_TIMEOUT_US  10000U
#define MUX_TIMEOUT_US  10000U

#define PLL_REF_MIN_MHZ MHZ(5)
#define PLL_VCO_MIN_MHZ MHZ(750)
#define PLL_VCO_MAX_MHZ MHZ(1600)
#define PLL_REFDIV_MAX  63U
#define PLL_FBDIV_MIN   16U
#define PLL_FBDIV_MAX   320U
#define PLL_POSTDIV_MAX 7U

// Deferred clk_sys parent when assigned-clocks selects a PLL before its rate configures it
static uint32_t s_sys_pending_parent;

static const struct pbl_clk_rp2350 *prv_rp2350(const struct pbl_clk_controller *ctrl) {
  return PBL_CONTAINER_OF(ctrl, const struct pbl_clk_rp2350, ctrl);
}

static uintptr_t prv_pll_base(const struct pbl_clk_rp2350 *clk, uint32_t id) {
  return (id == RP2350_CLK_PLL_SYS) ? clk->pll_sys : clk->pll_usb;
}

static const struct pbl_reset *prv_pll_rst(const struct pbl_clk_rp2350 *clk, uint32_t id) {
  return (id == RP2350_CLK_PLL_SYS) ? &clk->rst_pll_sys : &clk->rst_pll_usb;
}

static uintptr_t prv_tick_base(const struct pbl_clk_rp2350 *clk, uint32_t id) {
  switch (id) {
    case RP2350_CLK_TIMER0:
      return clk->ticks + RP2350_TICKS_TIMER0_OFFSET;
    case RP2350_CLK_TIMER1:
      return clk->ticks + RP2350_TICKS_TIMER1_OFFSET;
    default:
      return clk->ticks + RP2350_TICKS_WATCHDOG_OFFSET;
  }
}

static void prv_aux_offsets(uint32_t id, uint32_t *ctrl_off, uint32_t *div_off, uint32_t *div_mask,
                            uint32_t *max_div) {
  switch (id) {
    case RP2350_CLK_PERI:
      *ctrl_off = RP2350_CLOCKS_CLK_PERI_CTRL_OFFSET;
      *div_off = RP2350_CLOCKS_CLK_PERI_DIV_OFFSET;
      *div_mask = CLOCKS_CLK_PERI_DIV_INT_MASK;
      *max_div = 4U;
      break;
    case RP2350_CLK_USB:
      *ctrl_off = RP2350_CLOCKS_CLK_USB_CTRL_OFFSET;
      *div_off = RP2350_CLOCKS_CLK_USB_DIV_OFFSET;
      *div_mask = CLOCKS_CLK_USB_DIV_INT_MASK;
      *max_div = 16U;
      break;
    default:
      *ctrl_off = RP2350_CLOCKS_CLK_ADC_CTRL_OFFSET;
      *div_off = RP2350_CLOCKS_CLK_ADC_DIV_OFFSET;
      *div_mask = CLOCKS_CLK_ADC_DIV_INT_MASK;
      *max_div = 16U;
      break;
  }
}

static bool prv_pll_ready(uintptr_t pll) {
  return (pbl_readl(pll + RP2350_PLL_CS_OFFSET) & PLL_CS_LOCK) != 0U &&
         (pbl_readl(pll + RP2350_PLL_PWR_OFFSET) &
          (PLL_PWR_PD | PLL_PWR_VCOPD | PLL_PWR_POSTDIVPD)) == 0U;
}

static int prv_wait_selected(uintptr_t reg, uint32_t mask) {
  return PBL_POLL_BUSY_US((pbl_readl(reg) & mask) != 0U, 1U, MUX_TIMEOUT_US);
}

static uint32_t prv_div_int(uint32_t reg_val, uint32_t mask, uint32_t zero_div) {
  uint32_t div = PBL_FIELD_GET(mask, reg_val);

  return (div == 0U) ? zero_div : div;
}

static void prv_update_core_clock(const struct pbl_clk_controller *ctrl) {
  uint64_t rate_mhz;

  if (pbl_clk_get_rate(&(struct pbl_clk)PBL_CLK(ctrl, RP2350_CLK_SYS), &rate_mhz) == 0 &&
      rate_mhz > 0U) {
    pbl_cycles_per_sec_set((uint32_t)(rate_mhz / PBL_MILLIHZ_PER_HZ));
  }
}

static int prv_get_sys_parent(const struct pbl_clk_controller *ctrl, struct pbl_clk *parent) {
  const struct pbl_clk_rp2350 *clk = prv_rp2350(ctrl);
  uint32_t sel = pbl_readl(clk->clocks + RP2350_CLOCKS_CLK_SYS_SELECTED_OFFSET);

  if ((sel & PBL_BIT(CLOCKS_CLK_SYS_CTRL_SRC_REF)) != 0U) {
    *parent = (struct pbl_clk)PBL_CLK(ctrl, RP2350_CLK_REF);
    return 0;
  }

  switch (PBL_FIELD_GET(CLOCKS_CLK_CTRL_AUXSRC_MASK,
                        pbl_readl(clk->clocks + RP2350_CLOCKS_CLK_SYS_CTRL_OFFSET))) {
    case CLOCKS_CLK_SYS_CTRL_AUXSRC_PLL_SYS:
      *parent = (struct pbl_clk)PBL_CLK(ctrl, RP2350_CLK_PLL_SYS);
      return 0;
    case CLOCKS_CLK_SYS_CTRL_AUXSRC_PLL_USB:
      *parent = (struct pbl_clk)PBL_CLK(ctrl, RP2350_CLK_PLL_USB);
      return 0;
    case CLOCKS_CLK_SYS_CTRL_AUXSRC_ROSC:
      *parent = (struct pbl_clk)PBL_CLK(ctrl, RP2350_CLK_ROSC);
      return 0;
    case CLOCKS_CLK_SYS_CTRL_AUXSRC_XOSC:
      *parent = (struct pbl_clk)PBL_CLK(ctrl, RP2350_CLK_XOSC);
      return 0;
    default:
      return -ENOTSUP;
  }
}

static int prv_set_sys_parent(const struct pbl_clk_controller *ctrl, const struct pbl_clk *parent) {
  const struct pbl_clk_rp2350 *clk = prv_rp2350(ctrl);
  uintptr_t ctrl_reg = clk->clocks + RP2350_CLOCKS_CLK_SYS_CTRL_OFFSET;
  uintptr_t sel_reg = clk->clocks + RP2350_CLOCKS_CLK_SYS_SELECTED_OFFSET;
  uint32_t auxsrc;
  int ret;

  if (parent->ctrl != ctrl) {
    return -EINVAL;
  }

  if (parent->id == RP2350_CLK_REF) {
    pbl_writel(CLOCKS_CLK_SYS_CTRL_SRC,
               clk->clocks + RP2350_REG_ALIAS_CLR + RP2350_CLOCKS_CLK_SYS_CTRL_OFFSET);
    ret = prv_wait_selected(sel_reg, PBL_BIT(CLOCKS_CLK_SYS_CTRL_SRC_REF));
    if (ret == 0) {
      prv_update_core_clock(ctrl);
    }
    return ret;
  }

  switch (parent->id) {
    case RP2350_CLK_PLL_SYS:
    case RP2350_CLK_PLL_USB:
      if (!prv_pll_ready(prv_pll_base(clk, parent->id))) {
        s_sys_pending_parent = parent->id;
        return 0;
      }
      auxsrc = (parent->id == RP2350_CLK_PLL_SYS) ? CLOCKS_CLK_SYS_CTRL_AUXSRC_PLL_SYS
                                                  : CLOCKS_CLK_SYS_CTRL_AUXSRC_PLL_USB;
      break;
    case RP2350_CLK_ROSC:
      auxsrc = CLOCKS_CLK_SYS_CTRL_AUXSRC_ROSC;
      break;
    case RP2350_CLK_XOSC:
      auxsrc = CLOCKS_CLK_SYS_CTRL_AUXSRC_XOSC;
      break;
    default:
      return -EINVAL;
  }

  // Move to glitchless clk_ref before changing the auxiliary mux
  pbl_writel(CLOCKS_CLK_SYS_CTRL_SRC,
             clk->clocks + RP2350_REG_ALIAS_CLR + RP2350_CLOCKS_CLK_SYS_CTRL_OFFSET);
  ret = prv_wait_selected(sel_reg, PBL_BIT(CLOCKS_CLK_SYS_CTRL_SRC_REF));
  if (ret != 0) {
    return ret;
  }

  pbl_modifyl(CLOCKS_CLK_CTRL_AUXSRC_MASK, PBL_FIELD_PREP(CLOCKS_CLK_CTRL_AUXSRC_MASK, auxsrc),
              ctrl_reg);
  pbl_writel(CLOCKS_CLK_SYS_CTRL_SRC,
             clk->clocks + RP2350_REG_ALIAS_SET + RP2350_CLOCKS_CLK_SYS_CTRL_OFFSET);
  ret = prv_wait_selected(sel_reg, PBL_BIT(CLOCKS_CLK_SYS_CTRL_SRC_AUX));
  if (ret == 0) {
    prv_update_core_clock(ctrl);
  }

  return ret;
}

static int prv_set_ref_parent(const struct pbl_clk_controller *ctrl, const struct pbl_clk *parent) {
  const struct pbl_clk_rp2350 *clk = prv_rp2350(ctrl);
  uintptr_t ctrl_reg = clk->clocks + RP2350_CLOCKS_CLK_REF_CTRL_OFFSET;
  uintptr_t sel_reg = clk->clocks + RP2350_CLOCKS_CLK_REF_SELECTED_OFFSET;
  uint32_t src;

  if (parent->ctrl != ctrl) {
    return -EINVAL;
  }

  switch (parent->id) {
    case RP2350_CLK_ROSC:
      src = CLOCKS_CLK_REF_CTRL_SRC_ROSC;
      break;
    case RP2350_CLK_XOSC:
      src = CLOCKS_CLK_REF_CTRL_SRC_XOSC;
      break;
    case RP2350_CLK_PLL_USB:
      if (!prv_pll_ready(clk->pll_usb)) {
        return -EIO;
      }
      // Switch away from aux before changing AUXSRC
      pbl_modifyl(CLOCKS_CLK_REF_CTRL_SRC_MASK,
                  PBL_FIELD_PREP(CLOCKS_CLK_REF_CTRL_SRC_MASK, CLOCKS_CLK_REF_CTRL_SRC_XOSC),
                  ctrl_reg);
      if (prv_wait_selected(sel_reg, PBL_BIT(CLOCKS_CLK_REF_CTRL_SRC_XOSC)) != 0) {
        return -ETIMEDOUT;
      }
      pbl_modifyl(CLOCKS_CLK_CTRL_AUXSRC_MASK,
                  PBL_FIELD_PREP(CLOCKS_CLK_CTRL_AUXSRC_MASK, CLOCKS_CLK_REF_CTRL_AUX_PLL_USB),
                  ctrl_reg);
      src = CLOCKS_CLK_REF_CTRL_SRC_AUX;
      break;
    default:
      return -EINVAL;
  }

  pbl_modifyl(CLOCKS_CLK_REF_CTRL_SRC_MASK, PBL_FIELD_PREP(CLOCKS_CLK_REF_CTRL_SRC_MASK, src),
              ctrl_reg);

  return prv_wait_selected(sel_reg, PBL_BIT(src));
}

static int prv_get_aux_parent(const struct pbl_clk_controller *ctrl, uint32_t id,
                              struct pbl_clk *parent) {
  const struct pbl_clk_rp2350 *clk = prv_rp2350(ctrl);
  uint32_t ctrl_off;
  uint32_t div_off;
  uint32_t div_mask;
  uint32_t max_div;
  uint32_t auxsrc;

  prv_aux_offsets(id, &ctrl_off, &div_off, &div_mask, &max_div);
  auxsrc = PBL_FIELD_GET(CLOCKS_CLK_CTRL_AUXSRC_MASK, pbl_readl(clk->clocks + ctrl_off));

  if (id == RP2350_CLK_PERI) {
    switch (auxsrc) {
      case CLOCKS_CLK_PERI_CTRL_AUXSRC_CLK_SYS:
        *parent = (struct pbl_clk)PBL_CLK(ctrl, RP2350_CLK_SYS);
        return 0;
      case CLOCKS_CLK_PERI_CTRL_AUXSRC_PLL_SYS:
        *parent = (struct pbl_clk)PBL_CLK(ctrl, RP2350_CLK_PLL_SYS);
        return 0;
      case CLOCKS_CLK_PERI_CTRL_AUXSRC_PLL_USB:
        *parent = (struct pbl_clk)PBL_CLK(ctrl, RP2350_CLK_PLL_USB);
        return 0;
      case CLOCKS_CLK_PERI_CTRL_AUXSRC_ROSC:
        *parent = (struct pbl_clk)PBL_CLK(ctrl, RP2350_CLK_ROSC);
        return 0;
      case CLOCKS_CLK_PERI_CTRL_AUXSRC_XOSC:
        *parent = (struct pbl_clk)PBL_CLK(ctrl, RP2350_CLK_XOSC);
        return 0;
      default:
        return -ENOTSUP;
    }
  }

  switch (auxsrc) {
    case CLOCKS_CLK_USB_CTRL_AUXSRC_PLL_USB:
      *parent = (struct pbl_clk)PBL_CLK(ctrl, RP2350_CLK_PLL_USB);
      return 0;
    case CLOCKS_CLK_USB_CTRL_AUXSRC_PLL_SYS:
      *parent = (struct pbl_clk)PBL_CLK(ctrl, RP2350_CLK_PLL_SYS);
      return 0;
    case CLOCKS_CLK_USB_CTRL_AUXSRC_ROSC:
      *parent = (struct pbl_clk)PBL_CLK(ctrl, RP2350_CLK_ROSC);
      return 0;
    case CLOCKS_CLK_USB_CTRL_AUXSRC_XOSC:
      *parent = (struct pbl_clk)PBL_CLK(ctrl, RP2350_CLK_XOSC);
      return 0;
    default:
      return -ENOTSUP;
  }
}

static int prv_set_aux_parent(const struct pbl_clk_controller *ctrl, uint32_t id,
                              const struct pbl_clk *parent) {
  const struct pbl_clk_rp2350 *clk = prv_rp2350(ctrl);
  uint32_t ctrl_off;
  uint32_t div_off;
  uint32_t div_mask;
  uint32_t max_div;
  uint32_t auxsrc;
  bool was_enabled;

  if (parent->ctrl != ctrl) {
    return -EINVAL;
  }

  if (id == RP2350_CLK_PERI) {
    switch (parent->id) {
      case RP2350_CLK_SYS:
        auxsrc = CLOCKS_CLK_PERI_CTRL_AUXSRC_CLK_SYS;
        break;
      case RP2350_CLK_PLL_SYS:
        auxsrc = CLOCKS_CLK_PERI_CTRL_AUXSRC_PLL_SYS;
        break;
      case RP2350_CLK_PLL_USB:
        auxsrc = CLOCKS_CLK_PERI_CTRL_AUXSRC_PLL_USB;
        break;
      case RP2350_CLK_ROSC:
        auxsrc = CLOCKS_CLK_PERI_CTRL_AUXSRC_ROSC;
        break;
      case RP2350_CLK_XOSC:
        auxsrc = CLOCKS_CLK_PERI_CTRL_AUXSRC_XOSC;
        break;
      default:
        return -EINVAL;
    }
  } else {
    switch (parent->id) {
      case RP2350_CLK_PLL_USB:
        auxsrc = CLOCKS_CLK_USB_CTRL_AUXSRC_PLL_USB;
        break;
      case RP2350_CLK_PLL_SYS:
        auxsrc = CLOCKS_CLK_USB_CTRL_AUXSRC_PLL_SYS;
        break;
      case RP2350_CLK_ROSC:
        auxsrc = CLOCKS_CLK_USB_CTRL_AUXSRC_ROSC;
        break;
      case RP2350_CLK_XOSC:
        auxsrc = CLOCKS_CLK_USB_CTRL_AUXSRC_XOSC;
        break;
      default:
        return -EINVAL;
    }
  }

  prv_aux_offsets(id, &ctrl_off, &div_off, &div_mask, &max_div);
  was_enabled = (pbl_readl(clk->clocks + ctrl_off) & CLOCKS_CLK_CTRL_ENABLE) != 0U;

  if (was_enabled) {
    pbl_writel(CLOCKS_CLK_CTRL_ENABLE, clk->clocks + RP2350_REG_ALIAS_CLR + ctrl_off);
    if (PBL_POLL_BUSY_US((pbl_readl(clk->clocks + ctrl_off) & CLOCKS_CLK_CTRL_ENABLED) == 0U, 1U,
                         MUX_TIMEOUT_US) != 0) {
      return -ETIMEDOUT;
    }
  }

  pbl_modifyl(CLOCKS_CLK_CTRL_AUXSRC_MASK, PBL_FIELD_PREP(CLOCKS_CLK_CTRL_AUXSRC_MASK, auxsrc),
              clk->clocks + ctrl_off);

  if (was_enabled) {
    pbl_writel(CLOCKS_CLK_CTRL_ENABLE, clk->clocks + RP2350_REG_ALIAS_SET + ctrl_off);
    if (PBL_POLL_BUSY_US((pbl_readl(clk->clocks + ctrl_off) & CLOCKS_CLK_CTRL_ENABLED) != 0U, 1U,
                         MUX_TIMEOUT_US) != 0) {
      return -ETIMEDOUT;
    }
  }

  return 0;
}

static int prv_enable(const struct pbl_clk_controller *ctrl, uint32_t id) {
  const struct pbl_clk_rp2350 *clk = prv_rp2350(ctrl);
  uint32_t ctrl_off;
  uint32_t div_off;
  uint32_t div_mask;
  uint32_t max_div;

  switch (id) {
    case RP2350_CLK_PERI:
    case RP2350_CLK_USB:
    case RP2350_CLK_ADC:
      prv_aux_offsets(id, &ctrl_off, &div_off, &div_mask, &max_div);
      pbl_writel(CLOCKS_CLK_CTRL_ENABLE, clk->clocks + RP2350_REG_ALIAS_SET + ctrl_off);
      return PBL_POLL_BUSY_US((pbl_readl(clk->clocks + ctrl_off) & CLOCKS_CLK_CTRL_ENABLED) != 0U,
                              1U, MUX_TIMEOUT_US);
    case RP2350_CLK_TIMER0:
    case RP2350_CLK_TIMER1:
    case RP2350_CLK_WATCHDOG: {
      uintptr_t tick = prv_tick_base(clk, id);
      uint64_t ref_mhz;
      uint32_t cycles;
      int ret;

      ret = pbl_clk_get_rate(&(struct pbl_clk)PBL_CLK(ctrl, RP2350_CLK_REF), &ref_mhz);
      if (ret != 0) {
        return ret;
      }

      cycles = (uint32_t)(ref_mhz / TICK_RATE_MHZ);
      if (cycles == 0U || cycles > TICKS_CYCLES_MASK) {
        return -EINVAL;
      }

      pbl_writel(0U, tick + RP2350_TICKS_CTRL_OFFSET);
      pbl_writel(cycles, tick + RP2350_TICKS_CYCLES_OFFSET);
      pbl_writel(TICKS_CTRL_ENABLE, tick + RP2350_TICKS_CTRL_OFFSET);
      return PBL_POLL_BUSY_US(
          (pbl_readl(tick + RP2350_TICKS_CTRL_OFFSET) & TICKS_CTRL_RUNNING) != 0U, 1U,
          MUX_TIMEOUT_US);
    }
    default:
      return 0;
  }
}

static int prv_disable(const struct pbl_clk_controller *ctrl, uint32_t id) {
  const struct pbl_clk_rp2350 *clk = prv_rp2350(ctrl);
  uint32_t ctrl_off;
  uint32_t div_off;
  uint32_t div_mask;
  uint32_t max_div;

  switch (id) {
    case RP2350_CLK_PERI:
    case RP2350_CLK_USB:
    case RP2350_CLK_ADC:
      prv_aux_offsets(id, &ctrl_off, &div_off, &div_mask, &max_div);
      pbl_writel(CLOCKS_CLK_CTRL_ENABLE, clk->clocks + RP2350_REG_ALIAS_CLR + ctrl_off);
      return PBL_POLL_BUSY_US((pbl_readl(clk->clocks + ctrl_off) & CLOCKS_CLK_CTRL_ENABLED) == 0U,
                              1U, MUX_TIMEOUT_US);
    case RP2350_CLK_TIMER0:
    case RP2350_CLK_TIMER1:
    case RP2350_CLK_WATCHDOG:
      pbl_writel(0U, prv_tick_base(clk, id) + RP2350_TICKS_CTRL_OFFSET);
      return 0;
    default:
      return 0;
  }
}

static int prv_get_rate(const struct pbl_clk_controller *ctrl, uint32_t id, uint64_t parent_mhz,
                        uint64_t *rate_mhz) {
  const struct pbl_clk_rp2350 *clk = prv_rp2350(ctrl);

  switch (id) {
    case RP2350_CLK_ROSC:
      *rate_mhz = ROSC_DEFAULT_MHZ;
      return 0;
    case RP2350_CLK_XOSC:
      *rate_mhz = parent_mhz;
      return 0;
    case RP2350_CLK_PLL_SYS:
    case RP2350_CLK_PLL_USB: {
      uintptr_t pll = prv_pll_base(clk, id);
      uint32_t cs;
      uint32_t fbdiv;
      uint32_t prim;
      uint32_t refdiv;
      uint32_t pd1;
      uint32_t pd2;

      if (!prv_pll_ready(pll)) {
        *rate_mhz = 0U;
        return 0;
      }

      cs = pbl_readl(pll + RP2350_PLL_CS_OFFSET);
      fbdiv = PBL_FIELD_GET(PLL_FBDIV_INT_MASK, pbl_readl(pll + RP2350_PLL_FBDIV_INT_OFFSET));
      prim = pbl_readl(pll + RP2350_PLL_PRIM_OFFSET);
      refdiv = PBL_FIELD_GET(PLL_CS_REFDIV_MASK, cs);
      pd1 = PBL_FIELD_GET(PLL_PRIM_POSTDIV1_MASK, prim);
      pd2 = PBL_FIELD_GET(PLL_PRIM_POSTDIV2_MASK, prim);
      if (refdiv == 0U || pd1 == 0U || pd2 == 0U) {
        return -EIO;
      }
      *rate_mhz = (parent_mhz / refdiv) * fbdiv / (pd1 * pd2);
      return 0;
    }
    case RP2350_CLK_REF: {
      uint32_t div = prv_div_int(pbl_readl(clk->clocks + RP2350_CLOCKS_CLK_REF_DIV_OFFSET),
                                 CLOCKS_CLK_REF_DIV_INT_MASK, 256U);
      *rate_mhz = parent_mhz / div;
      return 0;
    }
    case RP2350_CLK_SYS: {
      uint32_t div_reg = pbl_readl(clk->clocks + RP2350_CLOCKS_CLK_SYS_DIV_OFFSET);
      uint64_t div_int = PBL_FIELD_GET(CLOCKS_CLK_SYS_DIV_INT_MASK, div_reg);
      uint64_t div_frac = PBL_FIELD_GET(CLOCKS_CLK_SYS_DIV_FRAC_MASK, div_reg);
      uint64_t div_fp = (div_int == 0U ? 65536ULL : div_int) * 65536ULL + div_frac;

      *rate_mhz = (parent_mhz * 65536ULL) / div_fp;
      return 0;
    }
    case RP2350_CLK_PERI:
    case RP2350_CLK_USB:
    case RP2350_CLK_ADC: {
      uint32_t ctrl_off;
      uint32_t div_off;
      uint32_t div_mask;
      uint32_t max_div;
      uint32_t div;

      prv_aux_offsets(id, &ctrl_off, &div_off, &div_mask, &max_div);
      div = prv_div_int(pbl_readl(clk->clocks + div_off), div_mask, max_div);
      *rate_mhz = parent_mhz / div;
      return 0;
    }
    case RP2350_CLK_TIMER0:
    case RP2350_CLK_TIMER1:
    case RP2350_CLK_WATCHDOG: {
      uintptr_t tick = prv_tick_base(clk, id);

      if ((pbl_readl(tick + RP2350_TICKS_CTRL_OFFSET) & TICKS_CTRL_RUNNING) != 0U) {
        uint32_t cycles =
            prv_div_int(pbl_readl(tick + RP2350_TICKS_CYCLES_OFFSET), TICKS_CYCLES_MASK, 512U);
        *rate_mhz = parent_mhz / cycles;
      } else {
        *rate_mhz = TICK_RATE_MHZ;
      }
      return 0;
    }
    default:
      return -EINVAL;
  }
}

static int prv_get_parent(const struct pbl_clk_controller *ctrl, uint32_t id,
                          struct pbl_clk *parent) {
  const struct pbl_clk_rp2350 *clk = prv_rp2350(ctrl);

  switch (id) {
    case RP2350_CLK_ROSC:
      return -ENOENT;
    case RP2350_CLK_XOSC:
      *parent = clk->xosc_clk;
      return 0;
    case RP2350_CLK_PLL_SYS:
    case RP2350_CLK_PLL_USB:
      *parent = (struct pbl_clk)PBL_CLK(ctrl, RP2350_CLK_XOSC);
      return 0;
    case RP2350_CLK_REF: {
      uint32_t sel = pbl_readl(clk->clocks + RP2350_CLOCKS_CLK_REF_SELECTED_OFFSET);

      if ((sel & PBL_BIT(CLOCKS_CLK_REF_CTRL_SRC_XOSC)) != 0U) {
        *parent = (struct pbl_clk)PBL_CLK(ctrl, RP2350_CLK_XOSC);
      } else if ((sel & PBL_BIT(CLOCKS_CLK_REF_CTRL_SRC_AUX)) != 0U) {
        *parent = (struct pbl_clk)PBL_CLK(ctrl, RP2350_CLK_PLL_USB);
      } else {
        *parent = (struct pbl_clk)PBL_CLK(ctrl, RP2350_CLK_ROSC);
      }
      return 0;
    }
    case RP2350_CLK_SYS:
      return prv_get_sys_parent(ctrl, parent);
    case RP2350_CLK_PERI:
    case RP2350_CLK_USB:
    case RP2350_CLK_ADC:
      return prv_get_aux_parent(ctrl, id, parent);
    case RP2350_CLK_TIMER0:
    case RP2350_CLK_TIMER1:
    case RP2350_CLK_WATCHDOG:
      *parent = (struct pbl_clk)PBL_CLK(ctrl, RP2350_CLK_REF);
      return 0;
    default:
      return -EINVAL;
  }
}

static int prv_set_parent(const struct pbl_clk_controller *ctrl, uint32_t id,
                          const struct pbl_clk *parent) {
  switch (id) {
    case RP2350_CLK_REF:
      return prv_set_ref_parent(ctrl, parent);
    case RP2350_CLK_SYS:
      return prv_set_sys_parent(ctrl, parent);
    case RP2350_CLK_PERI:
    case RP2350_CLK_USB:
    case RP2350_CLK_ADC:
      return prv_set_aux_parent(ctrl, id, parent);
    default:
      return -ENOTSUP;
  }
}

static int prv_pll_find_dividers(uint64_t parent_mhz, uint64_t rate_mhz, uint32_t *out_refdiv,
                                 uint32_t *out_fbdiv, uint32_t *out_pd1, uint32_t *out_pd2) {
  for (uint32_t refdiv = 1U; refdiv <= PLL_REFDIV_MAX; refdiv++) {
    uint64_t ref_mhz;

    if (parent_mhz % refdiv != 0U) {
      continue;
    }
    ref_mhz = parent_mhz / refdiv;
    if (ref_mhz < PLL_REF_MIN_MHZ) {
      break;
    }

    for (uint32_t pd1 = PLL_POSTDIV_MAX; pd1 >= 1U; pd1--) {
      for (uint32_t pd2 = pd1; pd2 >= 1U; pd2--) {
        uint64_t vco_mhz = rate_mhz * pd1 * pd2;
        uint64_t fbdiv;

        if (vco_mhz < PLL_VCO_MIN_MHZ || vco_mhz > PLL_VCO_MAX_MHZ) {
          continue;
        }
        if (vco_mhz % ref_mhz != 0U || ref_mhz > vco_mhz / PLL_FBDIV_MIN) {
          continue;
        }
        fbdiv = vco_mhz / ref_mhz;
        if (fbdiv >= PLL_FBDIV_MIN && fbdiv <= PLL_FBDIV_MAX) {
          *out_refdiv = refdiv;
          *out_fbdiv = (uint32_t)fbdiv;
          *out_pd1 = pd1;
          *out_pd2 = pd2;
          return 0;
        }
      }
    }
  }

  return -EINVAL;
}

static int prv_pll_set_rate(const struct pbl_clk_controller *ctrl, uint32_t id, uint64_t rate_mhz,
                            uint64_t parent_mhz) {
  const struct pbl_clk_rp2350 *clk = prv_rp2350(ctrl);
  uintptr_t pll = prv_pll_base(clk, id);
  struct pbl_clk sys_parent;
  uint32_t refdiv;
  uint32_t fbdiv;
  uint32_t pd1;
  uint32_t pd2;
  uint32_t prim;
  int ret;

  if (rate_mhz == 0U || parent_mhz == 0U) {
    return -EINVAL;
  }

  ret = prv_pll_find_dividers(parent_mhz, rate_mhz, &refdiv, &fbdiv, &pd1, &pd2);
  if (ret != 0) {
    return ret;
  }

  prim = PBL_FIELD_PREP(PLL_PRIM_POSTDIV1_MASK, pd1) | PBL_FIELD_PREP(PLL_PRIM_POSTDIV2_MASK, pd2);

  if (prv_pll_ready(pll) &&
      PBL_FIELD_GET(PLL_CS_REFDIV_MASK, pbl_readl(pll + RP2350_PLL_CS_OFFSET)) == refdiv &&
      PBL_FIELD_GET(PLL_FBDIV_INT_MASK, pbl_readl(pll + RP2350_PLL_FBDIV_INT_OFFSET)) == fbdiv &&
      (pbl_readl(pll + RP2350_PLL_PRIM_OFFSET) &
       (PLL_PRIM_POSTDIV1_MASK | PLL_PRIM_POSTDIV2_MASK)) == prim) {
    return 0;
  }

  if (prv_get_sys_parent(ctrl, &sys_parent) == 0 && sys_parent.id == id) {
    s_sys_pending_parent = id;
    ret = prv_set_sys_parent(ctrl, &(struct pbl_clk)PBL_CLK(ctrl, RP2350_CLK_REF));
    if (ret != 0) {
      return ret;
    }
  }

  ret = pbl_reset_reset(prv_pll_rst(clk, id));
  if (ret != 0) {
    return ret;
  }

  pbl_writel(refdiv, pll + RP2350_PLL_CS_OFFSET);
  pbl_writel(fbdiv, pll + RP2350_PLL_FBDIV_INT_OFFSET);
  pbl_writel(PLL_PWR_PD | PLL_PWR_VCOPD, pll + RP2350_REG_ALIAS_CLR + RP2350_PLL_PWR_OFFSET);

  ret = PBL_POLL_BUSY_US((pbl_readl(pll + RP2350_PLL_CS_OFFSET) & PLL_CS_LOCK) != 0U, 1U,
                         PLL_TIMEOUT_US);
  if (ret != 0) {
    return ret;
  }

  pbl_writel(prim, pll + RP2350_PLL_PRIM_OFFSET);
  pbl_writel(PLL_PWR_POSTDIVPD, pll + RP2350_REG_ALIAS_CLR + RP2350_PLL_PWR_OFFSET);

  if (s_sys_pending_parent == id) {
    s_sys_pending_parent = 0U;
    ret = prv_set_sys_parent(ctrl, &(struct pbl_clk)PBL_CLK(ctrl, id));
  }

  return ret;
}

static int prv_set_rate(const struct pbl_clk_controller *ctrl, uint32_t id, uint64_t rate_mhz,
                        uint64_t parent_mhz) {
  const struct pbl_clk_rp2350 *clk = prv_rp2350(ctrl);

  if (id == RP2350_CLK_PLL_SYS || id == RP2350_CLK_PLL_USB) {
    return prv_pll_set_rate(ctrl, id, rate_mhz, parent_mhz);
  }

  if (rate_mhz == 0U || parent_mhz % rate_mhz != 0U) {
    return -EINVAL;
  }

  uint64_t div = parent_mhz / rate_mhz;

  switch (id) {
    case RP2350_CLK_REF:
      if (div < 1U || div > 256U) {
        return -EINVAL;
      }
      pbl_writel(PBL_FIELD_PREP(CLOCKS_CLK_REF_DIV_INT_MASK, (uint32_t)(div & 0xffU)),
                 clk->clocks + RP2350_CLOCKS_CLK_REF_DIV_OFFSET);
      return 0;
    case RP2350_CLK_SYS:
      if (div < 1U || div > 65536U) {
        return -EINVAL;
      }
      pbl_writel(PBL_FIELD_PREP(CLOCKS_CLK_SYS_DIV_INT_MASK, (uint32_t)(div & 0xffffU)),
                 clk->clocks + RP2350_CLOCKS_CLK_SYS_DIV_OFFSET);
      prv_update_core_clock(ctrl);
      return 0;
    case RP2350_CLK_PERI:
    case RP2350_CLK_USB:
    case RP2350_CLK_ADC: {
      uint32_t ctrl_off;
      uint32_t div_off;
      uint32_t div_mask;
      uint32_t max_div;

      prv_aux_offsets(id, &ctrl_off, &div_off, &div_mask, &max_div);
      if (div < 1U || div > max_div) {
        return -EINVAL;
      }
      pbl_writel(PBL_FIELD_PREP(div_mask, (uint32_t)(div == max_div ? 0U : div)),
                 clk->clocks + div_off);
      return 0;
    }
    default:
      return -ENOTSUP;
  }
}

const struct pbl_clk_controller_ops pbl_clk_rp2350_ops = {
  .enable = prv_enable,
  .disable = prv_disable,
  .get_rate = prv_get_rate,
  .get_parent = prv_get_parent,
  .set_parent = prv_set_parent,
  .set_rate = prv_set_rate,
};

static int prv_start_xosc(const struct pbl_clk_rp2350 *clk) {
  uint64_t xosc_mhz;
  uint32_t range;
  uint32_t startup;
  int ret;

  ret = pbl_clk_get_rate(&clk->xosc_clk, &xosc_mhz);
  if (ret != 0) {
    return ret;
  }

  if ((pbl_readl(clk->xosc + RP2350_XOSC_STATUS_OFFSET) & XOSC_STATUS_STABLE) != 0U) {
    return 0;
  }

  if (xosc_mhz <= MHZ(15)) {
    range = XOSC_CTRL_FREQ_RANGE_1_15MHZ;
  } else if (xosc_mhz <= MHZ(30)) {
    range = XOSC_CTRL_FREQ_RANGE_10_30MHZ;
  } else if (xosc_mhz <= MHZ(60)) {
    range = XOSC_CTRL_FREQ_RANGE_25_60MHZ;
  } else {
    range = XOSC_CTRL_FREQ_RANGE_40_100MHZ;
  }

  // Wait ~4 ms worth of crystal cycles so the crystal stabilizes even on fast-ramping supplies
  startup = ((uint32_t)(xosc_mhz / (256000ULL * PBL_MILLIHZ_PER_HZ)) + 1U) * 4U;
  if (startup > XOSC_STARTUP_DELAY_MASK) {
    startup = XOSC_STARTUP_DELAY_MASK;
  }

  pbl_writel(startup, clk->xosc + RP2350_XOSC_STARTUP_OFFSET);
  pbl_writel(PBL_FIELD_PREP(XOSC_CTRL_FREQ_RANGE_MASK, range) |
                 PBL_FIELD_PREP(XOSC_CTRL_ENABLE_MASK, XOSC_CTRL_ENABLE_ON),
             clk->xosc + RP2350_XOSC_CTRL_OFFSET);

  return PBL_POLL_BUSY_US(
      (pbl_readl(clk->xosc + RP2350_XOSC_STATUS_OFFSET) & XOSC_STATUS_STABLE) != 0U, 10U,
      XOSC_TIMEOUT_US);
}

int pbl_clk_rp2350_init(const struct pbl_device *dev) {
  const struct pbl_clk_rp2350 *clk = PBL_CONTAINER_OF(dev, const struct pbl_clk_rp2350, ctrl.dev);
  int ret;

  ret = pbl_device_init(&clk->xosc_clk.ctrl->dev);
  if (ret != 0) {
    return ret;
  }

  ret = pbl_device_init(&clk->rst_pll_sys.ctrl->dev);
  if (ret != 0) {
    return ret;
  }

  ret = pbl_device_init(&clk->rst_pll_usb.ctrl->dev);
  if (ret != 0) {
    return ret;
  }

  ret = prv_start_xosc(clk);
  if (ret != 0) {
    return ret;
  }

  // Switch clk_ref to XOSC and clk_sys to clk_ref before reconfiguring PLLs
  pbl_writel(PBL_FIELD_PREP(CLOCKS_CLK_REF_DIV_INT_MASK, 1U),
             clk->clocks + RP2350_CLOCKS_CLK_REF_DIV_OFFSET);
  ret = prv_set_ref_parent(&clk->ctrl, &(struct pbl_clk)PBL_CLK(&clk->ctrl, RP2350_CLK_XOSC));
  if (ret != 0) {
    return ret;
  }

  pbl_writel(PBL_FIELD_PREP(CLOCKS_CLK_SYS_DIV_INT_MASK, 1U),
             clk->clocks + RP2350_CLOCKS_CLK_SYS_DIV_OFFSET);
  ret = prv_set_sys_parent(&clk->ctrl, &(struct pbl_clk)PBL_CLK(&clk->ctrl, RP2350_CLK_REF));
  if (ret != 0) {
    return ret;
  }

  ret = pbl_clk_assign(clk->assigned);
  if (ret != 0) {
    return ret;
  }

  if (s_sys_pending_parent != 0U) {
    return -EINVAL;
  }

  prv_update_core_clock(&clk->ctrl);

  return 0;
}

#include PBL_DT_INSTANCES(raspberrypi_rp2350_clocks)
