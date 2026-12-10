/* SPDX-FileCopyrightText: 2026 Google LLC */
/* SPDX-License-Identifier: Apache-2.0 */

#include <errno.h>
#include <stdint.h>

#include <pbl/devicetree.h>
#include <pbl/drivers/adc/driver.h>
#include <pbl/drivers/clk.h>
#include <pbl/drivers/pinctrl.h>
#include <pbl/drivers/reset.h>
#include <pbl/kernel/delay.h>
#include <pbl/kernel/mmio.h>
#include <pbl/util/bits.h>
#include <pbl/util/misc.h>
#include <pbl/util/units.h>

#include <hardware/rp2350_adc.h>

#define ADC_MAX_CLK_HZ 48000000U
#define ADC_TIMEOUT_US 10000U
#define TEMP_SETTLE_US 10U
#define ADC_FULL_SCALE (RP2350_ADC_RESULT_MASK + 1U)

struct pbl_adc_rp2350 {
  struct pbl_adc adc;
  uintptr_t base;
  struct pbl_clk clk;
  struct pbl_reset rst;
  uint32_t vref_uv;
  uint8_t temp_channel;
  struct pbl_pinctrl pinctrl;
};

static const struct pbl_adc_rp2350 *prv_rp2350(const struct pbl_adc *dev) {
  return PBL_CONTAINER_OF(dev, const struct pbl_adc_rp2350, adc);
}

static int prv_init(const struct pbl_adc *dev) {
  const struct pbl_adc_rp2350 *adc = prv_rp2350(dev);
  uint64_t rate_mhz;
  int ret;

  if (adc->vref_uv == 0U) {
    return -EINVAL;
  }

  ret = pbl_clk_get_rate(&adc->clk, &rate_mhz);
  if (ret != 0) {
    return ret;
  }
  if (rate_mhz == 0U || rate_mhz > (uint64_t)ADC_MAX_CLK_HZ * PBL_MILLIHZ_PER_HZ) {
    return -EINVAL;
  }

  ret = pbl_pinctrl_select_state(&adc->pinctrl, PBL_PINCTRL_STATE_DEFAULT);
  if (ret != 0) {
    return ret;
  }

  ret = pbl_reset_reset(&adc->rst);
  if (ret != 0) {
    return ret;
  }

  ret = pbl_clk_enable(&adc->clk);
  if (ret != 0) {
    return ret;
  }

  pbl_writel(RP2350_ADC_CS_EN, adc->base + RP2350_ADC_CS_OFFSET);

  ret = PBL_POLL_BUSY_US((pbl_readl(adc->base + RP2350_ADC_CS_OFFSET) & RP2350_ADC_CS_READY) != 0U,
                         1U, ADC_TIMEOUT_US);

  pbl_writel(0U, adc->base + RP2350_ADC_CS_OFFSET);
  (void)pbl_clk_disable(&adc->clk);

  return ret;
}

static int prv_read(const struct pbl_adc *dev, uint32_t channel, int32_t *microvolt) {
  const struct pbl_adc_rp2350 *adc = prv_rp2350(dev);
  bool is_temp = channel == adc->temp_channel;
  uint32_t cs;
  uint32_t raw;
  int ret;

  if (microvolt == nullptr) {
    return -EINVAL;
  }

  ret = pbl_clk_enable(&adc->clk);
  if (ret != 0) {
    return ret;
  }

  cs = RP2350_ADC_CS_EN | RP2350_ADC_CS_ERR_STICKY |
       PBL_FIELD_PREP(RP2350_ADC_CS_AINSEL_MASK, channel);
  if (is_temp) {
    cs |= RP2350_ADC_CS_TS_EN;
  }
  pbl_writel(cs, adc->base + RP2350_ADC_CS_OFFSET);

  ret = PBL_POLL_BUSY_US((pbl_readl(adc->base + RP2350_ADC_CS_OFFSET) & RP2350_ADC_CS_READY) != 0U,
                         1U, ADC_TIMEOUT_US);
  if (ret == 0) {
    if (is_temp) {
      pbl_busy_wait_us(TEMP_SETTLE_US);
    }

    pbl_writel(cs | RP2350_ADC_CS_START_ONCE, adc->base + RP2350_ADC_CS_OFFSET);
    ret =
        PBL_POLL_BUSY_US((pbl_readl(adc->base + RP2350_ADC_CS_OFFSET) & RP2350_ADC_CS_READY) != 0U,
                         1U, ADC_TIMEOUT_US);
  }

  if (ret == 0 && (pbl_readl(adc->base + RP2350_ADC_CS_OFFSET) & RP2350_ADC_CS_ERR) != 0U) {
    ret = -EIO;
  }
  if (ret == 0) {
    raw = pbl_readl(adc->base + RP2350_ADC_RESULT_OFFSET) & RP2350_ADC_RESULT_MASK;
    *microvolt = (int32_t)(((uint64_t)raw * adc->vref_uv) / ADC_FULL_SCALE);
  }

  pbl_writel(0U, adc->base + RP2350_ADC_CS_OFFSET);
  (void)pbl_clk_disable(&adc->clk);

  return ret;
}

static const struct pbl_adc_ops s_adc_ops = {
  .init = prv_init,
  .read = prv_read,
};

#define PBL_ADC_RP2350_DEFINE(sym, _name, _base, _clk, _rst, _vref_uv, _temp_channel, _pinctrl)  \
  PBL_ADC_STATE_DEFINE(sym);                                                                     \
  PBL_DEVICE_INSTANCE(sym, struct pbl_adc_rp2350, struct pbl_adc, adc) {                         \
    .adc = PBL_ADC_INIT(sym, _name, nullptr, &s_adc_ops, (_temp_channel) + 1U), .base = (_base), \
    .clk = _clk, .rst = _rst, .vref_uv = (_vref_uv), .temp_channel = (_temp_channel),            \
    .pinctrl = PBL_PINCTRL(_pinctrl, nullptr, 0),                                                \
  }

#include PBL_DT_INSTANCES(raspberrypi_rp2350a_adc_adc)
