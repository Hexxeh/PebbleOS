/* SPDX-FileCopyrightText: 2026 Core Devices LLC */
/* SPDX-License-Identifier: Apache-2.0 */

#include <errno.h>
#include <stdint.h>

#include <pbl/devicetree.h>
#include <pbl/drivers/rng.h>
#include <pbl/drivers/rng/rp2350.h>
#include <pbl/kernel/assert.h>
#include <pbl/kernel/delay.h>
#include <pbl/kernel/irq.h>
#include <pbl/kernel/mmio.h>
#include <pbl/logging/logging.h>
#include <pbl/util/misc.h>

#include <hardware/rp2350_trng.h>

PBL_LOG_MODULE_DEFINE(driver_rng_rp2350, CONFIG_DRIVER_RNG_LOG_LEVEL);

#define EHR_WORDS       6U
#define SAMPLE_CYCLES   100U
#define TRNG_TIMEOUT_US 50000U
#define MAX_ATTEMPTS    16U

extern const struct pbl_rng_rp2350 pbl_rng_rp2350_inst;
static const struct pbl_rng_rp2350 *const s_rng = &pbl_rng_rp2350_inst;

static uint32_t s_cache[EHR_WORDS];
static uint32_t s_count;

static inline uint32_t prv_getreg(const struct pbl_rng_rp2350 *rng, uint32_t offset) {
  return pbl_readl(rng->base + offset);
}

static inline void prv_putreg(const struct pbl_rng_rp2350 *rng, uint32_t offset, uint32_t value) {
  pbl_writel(value, rng->base + offset);
}

static int prv_configure(const struct pbl_rng_rp2350 *rng) {
  int ret;

  prv_putreg(rng, RP2350_TRNG_SW_RESET_OFFSET, RP2350_TRNG_SW_RESET);
  pbl_busy_wait_us(1U);

  ret = PBL_POLL_BUSY_US((prv_getreg(rng, RP2350_TRNG_BUSY_OFFSET) & RP2350_TRNG_BUSY) == 0U, 1U,
                         TRNG_TIMEOUT_US);
  if (ret != 0) {
    return ret;
  }

  prv_putreg(rng, RP2350_TRNG_RNG_IMR_OFFSET, RP2350_TRNG_INT_ALL);
  prv_putreg(rng, RP2350_TRNG_SAMPLE_CNT1_OFFSET, SAMPLE_CYCLES);
  prv_putreg(rng, RP2350_TRNG_CONFIG_OFFSET, 0U);
  prv_putreg(rng, RP2350_TRNG_DEBUG_CONTROL_OFFSET, 0U);
  prv_putreg(rng, RP2350_TRNG_RNG_ICR_OFFSET, RP2350_TRNG_INT_ALL);
  prv_putreg(rng, RP2350_TRNG_RND_SOURCE_ENABLE_OFFSET, RP2350_TRNG_RND_SOURCE_EN);

  return 0;
}

static int prv_fill(const struct pbl_rng_rp2350 *rng) {
  for (uint32_t attempt = 0U; attempt < MAX_ATTEMPTS; attempt++) {
    uint32_t isr = 0U;
    int ret = PBL_POLL_BUSY_US(
        ((isr = prv_getreg(rng, RP2350_TRNG_RNG_ISR_OFFSET)) & RP2350_TRNG_INT_ALL) != 0U, 1U,
        TRNG_TIMEOUT_US);
    if (ret != 0) {
      return ret;
    }

    if ((isr & RP2350_TRNG_INT_AUTOCORR_ERR) != 0U) {
      // AUTOCORR_ERR sticks until SW_RESET, which also clears configuration registers.
      ret = prv_configure(rng);
      if (ret != 0) {
        return ret;
      }
      continue;
    }

    uint32_t errs = isr & (RP2350_TRNG_INT_VN_ERR | RP2350_TRNG_INT_CRNGT_ERR);
    if (errs != 0U) {
      prv_putreg(rng, RP2350_TRNG_RNG_ICR_OFFSET, errs);
    }

    if ((prv_getreg(rng, RP2350_TRNG_VALID_OFFSET) & RP2350_TRNG_VALID_EHR_VALID) == 0U) {
      continue;
    }

    for (uint32_t i = 0U; i < EHR_WORDS; i++) {
      s_cache[i] = prv_getreg(rng, RP2350_TRNG_EHR_DATA_OFFSET(i));
    }
    // Reading EHR_DATA5 clears TRNG_VALID and starts the next 192-bit sample cycle.
    prv_putreg(rng, RP2350_TRNG_RNG_ICR_OFFSET, RP2350_TRNG_INT_EHR_VALID);
    s_count = EHR_WORDS;
    return 0;
  }

  return -EIO;
}

int pbl_rng_rp2350_init(const struct pbl_device *dev) {
  const struct pbl_rng_rp2350 *rng = PBL_CONTAINER_OF(dev, const struct pbl_rng_rp2350, dev);
  int ret;

  ret = pbl_device_init(&rng->rst.ctrl->dev);
  if (ret == 0) {
    ret = pbl_reset_deassert(&rng->rst);
  }
  if (ret == 0) {
    ret = prv_configure(rng);
  }
  if (ret != 0) {
    return ret;
  }

  return 0;
}

int rng_rand(uint32_t *rand_out) {
  int ret = 0;

  if (rand_out == nullptr) {
    return -EINVAL;
  }

  PBL_ASSERTN(pbl_device_is_ready(&s_rng->dev));

  pbl_irq_lock();

  if (s_count == 0U) {
    ret = prv_fill(s_rng);
  }

  if (ret == 0) {
    s_count--;
    *rand_out = s_cache[s_count];
    s_cache[s_count] = 0U;
  }

  pbl_irq_unlock();

  if (ret != 0) {
    PBL_LOG_ERR("Random number generation failed: %d", ret);
  }

  return ret;
}

#include PBL_DT_INSTANCES(raspberrypi_rp2350_trng)
