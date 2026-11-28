/* SPDX-FileCopyrightText: 2026 Core Devices LLC */
/* SPDX-License-Identifier: Apache-2.0 */

#include <errno.h>
#include <stdint.h>
#include <string.h>

#include <pbl/drivers/mcu.h>
#include <pbl/util/size.h>

#define RP2350_OTP_DATA_BASE 0x40130000U
#define RP2350_CHIPID_WORDS  4U
#define RP2350_UID_SIZE      (RP2350_CHIPID_WORDS * sizeof(uint16_t))

int mcu_get_serial(void *buf, size_t *buf_sz) {
  const volatile uint16_t *chipid = (const volatile uint16_t *)RP2350_OTP_DATA_BASE;
  uint16_t raw[RP2350_CHIPID_WORDS];

  if (*buf_sz < RP2350_UID_SIZE) {
    return -ENOSPC;
  }

  for (size_t i = 0U; i < PBL_ARRAY_SIZE(raw); i++) {
    raw[i] = chipid[i];
  }

  memcpy(buf, raw, sizeof(raw));
  *buf_sz = RP2350_UID_SIZE;

  return 0;
}
