/* SPDX-FileCopyrightText: 2026 Core Devices LLC */
/* SPDX-License-Identifier: Apache-2.0 */

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>

#include <pbl/devicetree.h>
#include <pbl/drivers/clk.h>
#include <pbl/drivers/rtc.h>
#include <pbl/drivers/rtc/rp2350.h>
#include <pbl/kernel/delay.h>
#include <pbl/kernel/irq.h>
#include <pbl/kernel/mmio.h>
#include <pbl/util/misc.h>

#include <hardware/rp2350_powman.h>
#include <hardware/rp2350_reg.h>

#define POWMAN_TIMEOUT_US 10000U

static const struct pbl_rtc_rp2350 *prv_rtc(const struct pbl_rtc *dev) {
  return PBL_CONTAINER_OF(dev, const struct pbl_rtc_rp2350, rtc);
}

static inline uint32_t prv_read(const struct pbl_rtc_rp2350 *rtc, uint32_t offset) {
  return pbl_readl(rtc->base + offset);
}

static inline void prv_write(const struct pbl_rtc_rp2350 *rtc, uint32_t offset, uint32_t val) {
  pbl_writel(RP2350_POWMAN_PASSWORD | (val & 0xffffU), rtc->base + offset);
}

static inline void prv_set(const struct pbl_rtc_rp2350 *rtc, uint32_t offset, uint32_t bits) {
  pbl_writel(RP2350_POWMAN_PASSWORD | (bits & 0xffffU), rtc->base + RP2350_REG_ALIAS_SET + offset);
}

static inline void prv_clr(const struct pbl_rtc_rp2350 *rtc, uint32_t offset, uint32_t bits) {
  pbl_writel(RP2350_POWMAN_PASSWORD | (bits & 0xffffU), rtc->base + RP2350_REG_ALIAS_CLR + offset);
}

static uint64_t prv_read_ms(const struct pbl_rtc_rp2350 *rtc) {
  uint32_t hi = prv_read(rtc, RP2350_POWMAN_READ_TIME_UPPER_OFFSET);
  uint32_t lo;

  for (;;) {
    lo = prv_read(rtc, RP2350_POWMAN_READ_TIME_LOWER_OFFSET);
    uint32_t next_hi = prv_read(rtc, RP2350_POWMAN_READ_TIME_UPPER_OFFSET);
    if (hi == next_hi) {
      return ((uint64_t)hi << 32) | lo;
    }
    hi = next_hi;
  }
}

static int prv_get_time(const struct pbl_rtc *dev, time_t *t) {
  if (t == nullptr) {
    return -EINVAL;
  }

  *t = (time_t)(prv_read_ms(prv_rtc(dev)) / 1000ULL);
  return 0;
}

static int prv_set_time(const struct pbl_rtc *dev, time_t t) {
  const struct pbl_rtc_rp2350 *rtc = prv_rtc(dev);
  uint64_t ms;
  bool running;

  if (t < 0) {
    return -EINVAL;
  }

  ms = (uint64_t)t * 1000ULL;

  pbl_irq_lock();
  running = (prv_read(rtc, RP2350_POWMAN_TIMER_OFFSET) & RP2350_POWMAN_TIMER_RUN) != 0U;
  if (running) {
    prv_clr(rtc, RP2350_POWMAN_TIMER_OFFSET, RP2350_POWMAN_TIMER_RUN);
  }
  prv_write(rtc, RP2350_POWMAN_SET_TIME_15TO0_OFFSET, (uint32_t)ms);
  prv_write(rtc, RP2350_POWMAN_SET_TIME_31TO16_OFFSET, (uint32_t)(ms >> 16));
  prv_write(rtc, RP2350_POWMAN_SET_TIME_47TO32_OFFSET, (uint32_t)(ms >> 32));
  prv_write(rtc, RP2350_POWMAN_SET_TIME_63TO48_OFFSET, (uint32_t)(ms >> 48));
  if (running) {
    prv_set(rtc, RP2350_POWMAN_TIMER_OFFSET, RP2350_POWMAN_TIMER_RUN);
  }
  pbl_irq_unlock();

  return 0;
}

static int prv_set_alarm(const struct pbl_rtc *dev, time_t t, pbl_rtc_alarm_callback_t cb,
                         void *user_data) {
  const struct pbl_rtc_rp2350 *rtc = prv_rtc(dev);
  time_t now;
  uint64_t ms;

  if (t < 0) {
    return -EINVAL;
  }

  now = (time_t)(prv_read_ms(rtc) / 1000ULL);
  if (t <= now) {
    return -EINVAL;
  }

  ms = (uint64_t)t * 1000ULL;

  pbl_irq_lock();
  prv_clr(rtc, RP2350_POWMAN_INTE_OFFSET, RP2350_POWMAN_INT_TIMER);
  prv_clr(rtc, RP2350_POWMAN_TIMER_OFFSET, RP2350_POWMAN_TIMER_ALARM_ENAB);
  rtc->state->alarm_cb = cb;
  rtc->state->alarm_user_data = user_data;
  prv_write(rtc, RP2350_POWMAN_ALARM_TIME_15TO0_OFFSET, (uint32_t)ms);
  prv_write(rtc, RP2350_POWMAN_ALARM_TIME_31TO16_OFFSET, (uint32_t)(ms >> 16));
  prv_write(rtc, RP2350_POWMAN_ALARM_TIME_47TO32_OFFSET, (uint32_t)(ms >> 32));
  prv_write(rtc, RP2350_POWMAN_ALARM_TIME_63TO48_OFFSET, (uint32_t)(ms >> 48));
  prv_clr(rtc, RP2350_POWMAN_TIMER_OFFSET, RP2350_POWMAN_TIMER_ALARM);
  prv_set(rtc, RP2350_POWMAN_TIMER_OFFSET, RP2350_POWMAN_TIMER_ALARM_ENAB);
  prv_set(rtc, RP2350_POWMAN_INTE_OFFSET, RP2350_POWMAN_INT_TIMER);
  pbl_irq_unlock();

  return 0;
}

static int prv_cancel_alarm(const struct pbl_rtc *dev) {
  const struct pbl_rtc_rp2350 *rtc = prv_rtc(dev);

  pbl_irq_lock();
  prv_clr(rtc, RP2350_POWMAN_INTE_OFFSET, RP2350_POWMAN_INT_TIMER);
  prv_clr(rtc, RP2350_POWMAN_TIMER_OFFSET,
          RP2350_POWMAN_TIMER_ALARM_ENAB | RP2350_POWMAN_TIMER_ALARM);
  rtc->state->alarm_cb = nullptr;
  rtc->state->alarm_user_data = nullptr;
  pbl_irq_unlock();

  return 0;
}

void pbl_rtc_rp2350_isr(const struct pbl_rtc_rp2350 *rtc) {
  pbl_rtc_alarm_callback_t cb;
  void *user_data;

  if ((prv_read(rtc, RP2350_POWMAN_INTS_OFFSET) & RP2350_POWMAN_INT_TIMER) == 0U) {
    return;
  }

  prv_clr(rtc, RP2350_POWMAN_INTE_OFFSET, RP2350_POWMAN_INT_TIMER);
  prv_clr(rtc, RP2350_POWMAN_TIMER_OFFSET,
          RP2350_POWMAN_TIMER_ALARM_ENAB | RP2350_POWMAN_TIMER_ALARM);
  (void)prv_read(rtc, RP2350_POWMAN_INTS_OFFSET);

  cb = rtc->state->alarm_cb;
  user_data = rtc->state->alarm_user_data;
  rtc->state->alarm_cb = nullptr;
  rtc->state->alarm_user_data = nullptr;

  if (cb != nullptr) {
    cb(&rtc->rtc, user_data);
  }
}

int pbl_rtc_rp2350_init(const struct pbl_device *dev) {
  const struct pbl_rtc_rp2350 *rtc = PBL_CONTAINER_OF(dev, const struct pbl_rtc_rp2350, rtc.dev);
  uint64_t rate_mhz;
  uint32_t khz;
  uint32_t frac;
  uint32_t timer;
  int ret;

  ret = pbl_device_init(&rtc->clk.ctrl->dev);
  if (ret == 0) {
    ret = pbl_clk_enable(&rtc->clk);
  }
  if (ret == 0) {
    ret = pbl_clk_get_rate(&rtc->clk, &rate_mhz);
  }
  if (ret != 0) {
    return ret;
  }

  khz = (uint32_t)(rate_mhz / 1000000ULL);
  frac = (uint32_t)(((rate_mhz % 1000000ULL) * 65536ULL) / 1000000ULL);
  if (khz == 0U || khz > UINT16_MAX) {
    return -EINVAL;
  }

  prv_clr(rtc, RP2350_POWMAN_INTE_OFFSET, RP2350_POWMAN_INT_TIMER);
  prv_clr(rtc, RP2350_POWMAN_TIMER_OFFSET,
          RP2350_POWMAN_TIMER_ALARM_ENAB | RP2350_POWMAN_TIMER_ALARM);
  pbl_irq_enable(rtc->irq);

  timer = prv_read(rtc, RP2350_POWMAN_TIMER_OFFSET);
  if ((timer & (RP2350_POWMAN_TIMER_RUN | RP2350_POWMAN_TIMER_USING_XOSC)) !=
      (RP2350_POWMAN_TIMER_RUN | RP2350_POWMAN_TIMER_USING_XOSC)) {
    prv_clr(rtc, RP2350_POWMAN_TIMER_OFFSET, RP2350_POWMAN_TIMER_RUN);
    prv_write(rtc, RP2350_POWMAN_XOSC_FREQ_KHZ_INT_OFFSET, khz);
    prv_write(rtc, RP2350_POWMAN_XOSC_FREQ_KHZ_FRAC_OFFSET, frac);
    prv_set(rtc, RP2350_POWMAN_TIMER_OFFSET, RP2350_POWMAN_TIMER_USE_XOSC);
    prv_set(rtc, RP2350_POWMAN_TIMER_OFFSET, RP2350_POWMAN_TIMER_RUN);
    return PBL_POLL_BUSY_US(
        (prv_read(rtc, RP2350_POWMAN_TIMER_OFFSET) & RP2350_POWMAN_TIMER_USING_XOSC) != 0U, 1U,
        POWMAN_TIMEOUT_US);
  }

  return 0;
}

const struct pbl_rtc_ops pbl_rtc_rp2350_ops = {
  .get_time = prv_get_time,
  .set_time = prv_set_time,
  .set_alarm = prv_set_alarm,
  .cancel_alarm = prv_cancel_alarm,
};

#include PBL_DT_INSTANCES(raspberrypi_rp2350_powman_rtc)
