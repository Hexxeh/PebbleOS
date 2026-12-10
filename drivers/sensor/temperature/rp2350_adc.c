/* SPDX-FileCopyrightText: 2026 Google LLC */
/* SPDX-License-Identifier: Apache-2.0 */

#include <stdint.h>

#include <pbl/devicetree.h>
#include <pbl/drivers/adc/driver.h>
#include <pbl/drivers/sensor/driver.h>
#include <pbl/kernel/time.h>
#include <pbl/util/byteorder.h>
#include <pbl/util/misc.h>
#include <pbl/util/size.h>

// RP2350 datasheet: T = 27 C - (Vbe - 0.706 V) / 1.721 mV/C
#define TEMP_REF_MC         27000
#define TEMP_REF_VBE_UV     706000
#define TEMP_SLOPE_UV_PER_C 1721LL
#define TEMP_MC_PER_C       1000LL

struct pbl_temp_rp2350_adc {
  struct pbl_sensor sensor;
  const struct pbl_adc *adc;
  uint32_t channel;
};

static const struct pbl_sensor_chan s_chans[] = {
  PBL_SENSOR_CHAN(PBL_SENSOR_TEMP, PBL_SENSOR_MOD_NONE, 0, PBL_SENSOR_FMT_S32_LE, 1, 1, -3, 0),
};

static int prv_read(const struct pbl_sensor *dev, enum pbl_sensor_type type,
                    struct pbl_sensor_frame *frame) {
  const struct pbl_temp_rp2350_adc *t =
      PBL_CONTAINER_OF(dev, const struct pbl_temp_rp2350_adc, sensor);
  const struct pbl_adc_channel ch = PBL_ADC_CHANNEL(t->adc, t->channel);
  int32_t v_uv;
  int32_t millicelsius;
  int ret;

  ret = pbl_adc_read(&ch, &v_uv);
  if (ret != 0) {
    return ret;
  }

  millicelsius = TEMP_REF_MC + (int32_t)(((int64_t)(TEMP_REF_VBE_UV - v_uv) * TEMP_MC_PER_C) /
                                         TEMP_SLOPE_UV_PER_C);
  pbl_put_le32((uint32_t)millicelsius, frame->data);
  frame->chans = s_chans;
  frame->num_chans = PBL_ARRAY_SIZE(s_chans);
  frame->timestamp_us = pbl_uptime_us();

  return 0;
}

static const struct pbl_sensor_ops s_ops = {
  .read = prv_read,
};

#define PBL_TEMP_RP2350_ADC_DEFINE(sym, _name, _adc, _channel)                                     \
  PBL_SENSOR_STATE_DEFINE(sym);                                                                    \
  PBL_DEVICE_INSTANCE(sym, struct pbl_temp_rp2350_adc, struct pbl_sensor, sensor) {                \
    .sensor =                                                                                      \
        PBL_SENSOR_INIT(sym, _name, &(_adc)->dev, &s_ops, s_chans, 0U, PBL_SENSOR_MOUNT_IDENTITY), \
    .adc = (_adc), .channel = (_channel),                                                          \
  }

#include PBL_DT_INSTANCES(raspberrypi_rp2350a_adc_sensor)
