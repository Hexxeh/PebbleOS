/* SPDX-FileCopyrightText: 2026 Core Devices LLC */
/* SPDX-License-Identifier: Apache-2.0 */

#include <stdbool.h>
#include <stdint.h>

#include <pbl/drivers/clk/rp2350.h>
#include <pbl/drivers/reset/rp2350.h>
#include <pbl/drivers/timer.h>
#include <pbl/kernel/irq.h>
#include <pbl/kernel/mmio.h>
#include <pbl/util/units.h>

#include <devicetree/regs.h>
#include <hardware/rp2350_reg.h>
#include <hardware/rp2350_timer.h>

#define MIN_DELTA 2U

#define TIMER_BASE PBL_DT_REG_RASPBERRYPI_RP2350_TIMER
#define TIMER_IRQN PBL_DT_IRQ_RASPBERRYPI_RP2350_TIMER

static const struct pbl_clk s_clk = PBL_CLK(RP2350_CLOCKS, PBL_DT_CLK_RASPBERRYPI_RP2350_TIMER);
static const struct pbl_reset s_rst = PBL_RESET(RP2350_RESETS, PBL_DT_RST_RASPBERRYPI_RP2350_TIMER);

static uint64_t s_rate_mhz;

static inline uint32_t prv_getreg(uint32_t offset) {
  return pbl_readl(TIMER_BASE + offset);
}

static inline void prv_putreg(uint32_t offset, uint32_t value) {
  pbl_writel(value, TIMER_BASE + offset);
}

static uint32_t prv_read(const struct pbl_clocksource *cs) {
  return prv_getreg(RP2350_TIMER_TIMERAWL_OFFSET);
}

// Alarms fire only on equality: disarm and force the interrupt if the target already passed
static void prv_set_next(const struct pbl_clockevent *ce, uint32_t delta) {
  uint32_t target = prv_read(nullptr) + delta;

  prv_putreg(RP2350_TIMER_ARMED_OFFSET, RP2350_TIMER_ALARM0_BIT);
  prv_putreg(RP2350_REG_ALIAS_CLR + RP2350_TIMER_INTF_OFFSET, RP2350_TIMER_ALARM0_BIT);
  prv_putreg(RP2350_TIMER_INTR_OFFSET, RP2350_TIMER_ALARM0_BIT);
  prv_putreg(RP2350_REG_ALIAS_SET + RP2350_TIMER_INTE_OFFSET, RP2350_TIMER_ALARM0_BIT);
  prv_putreg(RP2350_TIMER_ALARM0_OFFSET, target);

  if ((int32_t)(target - prv_read(nullptr)) <= 0) {
    prv_putreg(RP2350_TIMER_ARMED_OFFSET, RP2350_TIMER_ALARM0_BIT);
    if ((prv_getreg(RP2350_TIMER_INTR_OFFSET) & RP2350_TIMER_ALARM0_BIT) == 0U) {
      prv_putreg(RP2350_REG_ALIAS_SET + RP2350_TIMER_INTF_OFFSET, RP2350_TIMER_ALARM0_BIT);
    }
  }
}

static void prv_shutdown(const struct pbl_clockevent *ce) {
  prv_putreg(RP2350_TIMER_ARMED_OFFSET, RP2350_TIMER_ALARM0_BIT);
  prv_putreg(RP2350_REG_ALIAS_CLR + RP2350_TIMER_INTE_OFFSET, RP2350_TIMER_ALARM0_BIT);
  prv_putreg(RP2350_REG_ALIAS_CLR + RP2350_TIMER_INTF_OFFSET, RP2350_TIMER_ALARM0_BIT);
  prv_putreg(RP2350_TIMER_INTR_OFFSET, RP2350_TIMER_ALARM0_BIT);
}

static int prv_init(const struct pbl_device *dev);

static const struct pbl_clocksource_ops s_cs_ops = {
  .read = prv_read,
};

static const struct pbl_clockevent_ops s_ce_ops = {
  .set_next = prv_set_next,
  .shutdown = prv_shutdown,
};

PBL_DEVICE_STATE_DEFINE(s_timer_cs);
static const struct pbl_clocksource s_timer_cs =
    PBL_CLOCKSOURCE_INIT(s_timer_cs, "timer", prv_init, nullptr, &s_cs_ops, 32);

PBL_DEVICE_STATE_DEFINE(s_timer_ce);
static const struct pbl_clockevent s_timer_ce = PBL_CLOCKEVENT_INIT(
    s_timer_ce, "timer", prv_init, nullptr, &s_ce_ops, MIN_DELTA, UINT32_MAX / 2U);

const struct pbl_clocksource *const pbl_system_clocksource = &s_timer_cs;
const struct pbl_clockevent *const pbl_system_clockevent = &s_timer_ce;

static void prv_isr(void) {
  if ((prv_getreg(RP2350_TIMER_INTS_OFFSET) & RP2350_TIMER_ALARM0_BIT) == 0U) {
    return;
  }

  prv_putreg(RP2350_REG_ALIAS_CLR + RP2350_TIMER_INTF_OFFSET, RP2350_TIMER_ALARM0_BIT);
  prv_putreg(RP2350_TIMER_INTR_OFFSET, RP2350_TIMER_ALARM0_BIT);
  // Flush the write so the interrupt does not re-enter on return
  (void)prv_getreg(RP2350_TIMER_INTR_OFFSET);

  pbl_clockevent_handler(&s_timer_ce);
}

PBL_IRQ_CONNECT_NUM(TIMER_IRQN, CONFIG_TIMER_RP2350_IRQ_PRIO, prv_isr, , 0);

static int prv_start(void) {
  int ret;

  ret = pbl_device_init(&RP2350_CLOCKS->dev);
  if (ret == 0) {
    ret = pbl_device_init(&RP2350_RESETS->dev);
  }
  if (ret == 0) {
    ret = pbl_clk_enable(&s_clk);
  }
  if (ret == 0) {
    ret = pbl_reset_deassert(&s_rst);
  }
  if (ret == 0) {
    ret = pbl_clk_get_rate(&s_clk, &s_rate_mhz);
  }
  if (ret != 0) {
    return ret;
  }

  prv_putreg(RP2350_TIMER_ARMED_OFFSET, UINT32_MAX);
  prv_putreg(RP2350_TIMER_INTE_OFFSET, 0U);
  prv_putreg(RP2350_TIMER_INTF_OFFSET, 0U);
  prv_putreg(RP2350_TIMER_INTR_OFFSET, UINT32_MAX);

  pbl_irq_enable(TIMER_IRQN);

  return 0;
}

// Both devices share the counter.
static int prv_init(const struct pbl_device *dev) {
  static bool s_started;
  int ret;

  if (!s_started) {
    ret = prv_start();
    if (ret != 0) {
      return ret;
    }
    s_started = true;
  }

  if (dev == &s_timer_cs.dev) {
    pbl_clocksource_set_mhz(&s_timer_cs, s_rate_mhz);
  } else {
    pbl_clockevent_set_hz(&s_timer_ce, (uint32_t)(s_rate_mhz / PBL_MILLIHZ_PER_HZ));
  }

  return 0;
}
