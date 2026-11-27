/* SPDX-FileCopyrightText: 2026 Core Devices LLC */
/* SPDX-License-Identifier: Apache-2.0 */

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>

#include <pbl/devicetree.h>
#include <pbl/drivers/watchdog.h>
#include <pbl/drivers/watchdog/rp2350.h>
#include <pbl/kernel/mmio.h>
#include <pbl/util/misc.h>

#include <hardware/rp2350_psm.h>
#include <hardware/rp2350_reg.h>
#include <hardware/rp2350_watchdog.h>

// Magic value in SCRATCH4 tells the bootrom that a watchdog reset is not a rescue reboot.
#define WATCHDOG_NON_REBOOT_MAGIC 0x6ab73121U

extern const struct pbl_watchdog_rp2350 pbl_watchdog_rp2350_inst;
static const struct pbl_watchdog_rp2350 *const s_wdt = &pbl_watchdog_rp2350_inst;

static struct pbl_mcu_reboot_reason s_cached_reset_flag;
static uintptr_t s_base;
static uintptr_t s_psm;
static uint32_t s_reload;

void watchdog_init(void) {
  if (s_base == 0U) {
    return;
  }

  pbl_writel(RP2350_WATCHDOG_CTRL_ENABLE,
             s_base + RP2350_REG_ALIAS_CLR + RP2350_WATCHDOG_CTRL_OFFSET);
  pbl_writel(RP2350_PSM_WDSEL_DEFAULT, s_psm + RP2350_REG_ALIAS_SET + RP2350_PSM_WDSEL_OFFSET);
  pbl_writel(RP2350_WATCHDOG_CTRL_PAUSE_DBG0 | RP2350_WATCHDOG_CTRL_PAUSE_DBG1 |
                 RP2350_WATCHDOG_CTRL_PAUSE_JTAG,
             s_base + RP2350_REG_ALIAS_SET + RP2350_WATCHDOG_CTRL_OFFSET);
  pbl_writel(WATCHDOG_NON_REBOOT_MAGIC, s_base + RP2350_WATCHDOG_SCRATCH4_OFFSET);
  pbl_writel(s_reload, s_base + RP2350_WATCHDOG_LOAD_OFFSET);
}

void watchdog_start(void) {
  if (s_base == 0U) {
    return;
  }

  pbl_writel(s_reload, s_base + RP2350_WATCHDOG_LOAD_OFFSET);
  pbl_writel(RP2350_WATCHDOG_CTRL_ENABLE,
             s_base + RP2350_REG_ALIAS_SET + RP2350_WATCHDOG_CTRL_OFFSET);
}

void watchdog_stop(void) {
  if (s_base == 0U) {
    return;
  }

  pbl_writel(RP2350_WATCHDOG_CTRL_ENABLE,
             s_base + RP2350_REG_ALIAS_CLR + RP2350_WATCHDOG_CTRL_OFFSET);
}

void watchdog_feed(void) {
  if (s_base == 0U) {
    return;
  }

  pbl_writel(s_reload, s_base + RP2350_WATCHDOG_LOAD_OFFSET);
}

bool watchdog_check_reset_flag(void) {
  return (pbl_readl(s_wdt->base + RP2350_WATCHDOG_REASON_OFFSET) & RP2350_WATCHDOG_REASON_TIMER) !=
         0U;
}

struct pbl_mcu_reboot_reason watchdog_clear_reset_flag(void) {
  uint32_t reason = pbl_readl(s_wdt->base + RP2350_WATCHDOG_REASON_OFFSET);

  s_cached_reset_flag = (struct pbl_mcu_reboot_reason){
    .independent_watchdog_reset = (reason & RP2350_WATCHDOG_REASON_TIMER) != 0U,
    .software_reset = (reason & RP2350_WATCHDOG_REASON_FORCE) != 0U,
  };

  return s_cached_reset_flag;
}

struct pbl_mcu_reboot_reason watchdog_get_reset_flag(void) {
  return s_cached_reset_flag;
}

int pbl_watchdog_rp2350_init(const struct pbl_device *dev) {
  const struct pbl_watchdog_rp2350 *wdt =
      PBL_CONTAINER_OF(dev, const struct pbl_watchdog_rp2350, dev);
  uint64_t rate_mhz;
  uint64_t ticks;
  int ret;

  ret = pbl_device_init(&wdt->clk.ctrl->dev);
  if (ret != 0) {
    return ret;
  }

  ret = pbl_clk_enable(&wdt->clk);
  if (ret != 0) {
    return ret;
  }

  ret = pbl_clk_get_rate(&wdt->clk, &rate_mhz);
  if (ret != 0) {
    return ret;
  }

  ticks = (rate_mhz * CONFIG_WATCHDOG_TIMEOUT_MS) / 1000000ULL;
  if (ticks == 0ULL || ticks > RP2350_WATCHDOG_LOAD_MASK) {
    return -EINVAL;
  }

  s_base = wdt->base;
  s_psm = wdt->psm;
  s_reload = (uint32_t)ticks;

  watchdog_init();
  watchdog_start();

  return 0;
}

#include PBL_DT_INSTANCES(raspberrypi_rp2350_watchdog)
