/* SPDX-FileCopyrightText: 2026 Core Devices LLC */
/* SPDX-License-Identifier: Apache-2.0 */

#include <errno.h>
#include <stdint.h>

#include <pbl/devicetree.h>
#include <pbl/drivers/adc.h>
#include <pbl/drivers/clk.h>
#include <pbl/drivers/reset.h>
#include <pbl/kernel/delay.h>
#include <pbl/kernel/mmio.h>
#include <pbl/util/bits.h>
#include <pbl/util/misc.h>

#include <hardware/rp2350_adc.h>
#include <hardware/rp2350_reg.h>

#define ADC_TIMEOUT_US 10000U
#define TEMP_SETTLE_US 10U

struct pbl_adc_rp2350 {
  struct pbl_adc adc;
  uintptr_t base;
  struct pbl_clk clk;
  struct pbl_reset rst;
  uint32_t vref_uv;
  uint8_t temp_channel;
};

static const struct pbl_adc_rp2350 *prv_rp2350(const struct pbl_adc *dev) {
  return PBL_CONTAINER_OF(dev, const struct pbl_adc_rp2350, adc);
}

static int prv_init(const struct pbl_adc *dev) {
  const struct pbl_adc_rp2350 *adc = prv_rp2350(dev);
  int ret;

  ret = pbl_device_init(&adc->clk.ctrl->dev);
  if (ret == 0) {
    ret = pbl_device_init(&adc->rst.ctrl->dev);
  }
  if (ret == 0) {
    ret = pbl_clk_enable(&adc->clk);
  }
  if (ret == 0) {
    ret = pbl_reset_deassert(&adc->rst);
  }
  if (ret != 0) {
    return ret;
  }

  pbl_writel(RP2350_ADC_CS_EN, adc->base + RP2350_ADC_CS_OFFSET);

  return PBL_POLL_BUSY_US((pbl_readl(adc->base + RP2350_ADC_CS_OFFSET) & RP2350_ADC_CS_READY) != 0U,
                          1U, ADC_TIMEOUT_US);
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

  ret = PBL_POLL_BUSY_US((pbl_readl(adc->base + RP2350_ADC_CS_OFFSET) & RP2350_ADC_CS_READY) != 0U,
                         1U, ADC_TIMEOUT_US);
  if (ret != 0) {
    return ret;
  }

  cs = RP2350_ADC_CS_EN | RP2350_ADC_CS_ERR_STICKY |
       PBL_FIELD_PREP(RP2350_ADC_CS_AINSEL_MASK, channel);
  if (is_temp) {
    cs |= RP2350_ADC_CS_TS_EN;
    pbl_writel(cs, adc->base + RP2350_ADC_CS_OFFSET);
    pbl_busy_wait_us(TEMP_SETTLE_US);
  }

  pbl_writel(cs | RP2350_ADC_CS_START_ONCE, adc->base + RP2350_ADC_CS_OFFSET);

  ret = PBL_POLL_BUSY_US((pbl_readl(adc->base + RP2350_ADC_CS_OFFSET) & RP2350_ADC_CS_READY) != 0U,
                         1U, ADC_TIMEOUT_US);
  if (ret == 0 && (pbl_readl(adc->base + RP2350_ADC_CS_OFFSET) & RP2350_ADC_CS_ERR) != 0U) {
    ret = -EIO;
  }
  if (ret == 0) {
    raw = pbl_readl(adc->base + RP2350_ADC_RESULT_OFFSET) & RP2350_ADC_RESULT_MASK;
    *microvolt = (int32_t)(((uint64_t)raw * adc->vref_uv) / 4096U);
  }

  if (is_temp) {
    pbl_writel(RP2350_ADC_CS_TS_EN, adc->base + RP2350_REG_ALIAS_CLR + RP2350_ADC_CS_OFFSET);
  }

  return ret;
}

static const struct pbl_adc_ops s_adc_ops = {
  .init = prv_init,
  .read = prv_read,
};

#define PBL_ADC_RP2350_DEFINE(sym, _name, _base, _clk, _rst, _vref_uv, _temp_channel)            \
  PBL_ADC_STATE_DEFINE(sym);                                                                     \
  PBL_DEVICE_INSTANCE(sym, struct pbl_adc_rp2350, struct pbl_adc, adc) {                         \
    .adc = PBL_ADC_INIT(sym, _name, nullptr, &s_adc_ops, (_temp_channel) + 1U), .base = (_base), \
    .clk = _clk, .rst = _rst, .vref_uv = (_vref_uv), .temp_channel = (_temp_channel),            \
  }

#include PBL_DT_INSTANCES(raspberrypi_rp2350_adc_adc)
