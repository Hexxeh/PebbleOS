/* SPDX-FileCopyrightText: 2026 Core Devices LLC */
/* SPDX-License-Identifier: Apache-2.0 */

#include <stdint.h>

#include <pbl/devicetree.h>
#include <pbl/drivers/adc.h>
#include <pbl/drivers/temp.h>
#include <pbl/util/misc.h>

struct pbl_temp_rp2350_adc {
  struct pbl_temp temp;
  const struct pbl_adc *adc;
  uint32_t channel;
};

static int prv_read(const struct pbl_temp *dev, int32_t *millicelsius) {
  const struct pbl_temp_rp2350_adc *t =
      PBL_CONTAINER_OF(dev, const struct pbl_temp_rp2350_adc, temp);
  const struct pbl_adc_channel ch = PBL_ADC_CHANNEL(t->adc, t->channel);
  int32_t v_uv;
  int ret;

  ret = pbl_adc_read(&ch, &v_uv);
  if (ret != 0) {
    return ret;
  }

  *millicelsius = 27000 + (int32_t)(((int64_t)(706000 - v_uv) * 1000LL) / 1721LL);

  return 0;
}

static const struct pbl_temp_ops s_temp_ops = {
  .read = prv_read,
};

#define PBL_TEMP_RP2350_ADC_DEFINE(sym, _name, _adc, _channel)                   \
  PBL_TEMP_STATE_DEFINE(sym);                                                    \
  PBL_DEVICE_INSTANCE(sym, struct pbl_temp_rp2350_adc, struct pbl_temp, temp) {  \
    .temp = PBL_TEMP_INIT(sym, _name, &(_adc)->dev, &s_temp_ops), .adc = (_adc), \
    .channel = (_channel),                                                       \
  }

#include PBL_DT_INSTANCES(raspberrypi_rp2350_adc_temp)
