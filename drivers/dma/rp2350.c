/* SPDX-FileCopyrightText: 2026 Core Devices LLC */
/* SPDX-License-Identifier: Apache-2.0 */

#include <errno.h>

#include <pbl/devicetree.h>
#include <pbl/drivers/dma/rp2350.h>
#include <pbl/kernel/irq.h>
#include <pbl/kernel/mmio.h>
#include <pbl/util/bits.h>
#include <pbl/util/misc.h>

#include <hardware/rp2350_dma.h>

#define MAX_REQUEST 0x3fU

static_assert(PBL_DMA_RP2350_NUM_CHANNELS == RP2350_DMA_NUM_CHANNELS);

static const struct pbl_dma_rp2350 *prv_dmac(const struct pbl_dma_controller *ctrl) {
  return PBL_CONTAINER_OF(ctrl, const struct pbl_dma_rp2350, ctrl);
}

static inline uint32_t prv_getreg(const struct pbl_dma_controller *ctrl, uint32_t offset) {
  return pbl_readl(prv_dmac(ctrl)->base + offset);
}

static inline void prv_putreg(const struct pbl_dma_controller *ctrl, uint32_t offset,
                              uint32_t value) {
  pbl_writel(value, prv_dmac(ctrl)->base + offset);
}

int pbl_dma_rp2350_init(const struct pbl_device *dev) {
  const struct pbl_dma_controller *ctrl =
      PBL_CONTAINER_OF(dev, const struct pbl_dma_controller, dev);
  const struct pbl_dma_rp2350 *dma = prv_dmac(ctrl);
  int ret;

  ret = pbl_device_init(&dma->rst.ctrl->dev);
  if (ret != 0) {
    return ret;
  }

  ret = pbl_reset_reset(&dma->rst);
  if (ret != 0) {
    return ret;
  }

  prv_putreg(ctrl, RP2350_DMA_INTE0_OFFSET, 0U);
  prv_putreg(ctrl, RP2350_DMA_INTS0_OFFSET, 0xffffU);

  pbl_irq_enable(dma->irq);

  return 0;
}

static int prv_slave_config(const struct pbl_dma_controller *ctrl, const struct pbl_dma_chan *chan,
                            const struct pbl_dma_slave_config *cfg) {
  uint8_t channel = chan->channel;
  uint32_t ctrl_val;

  if ((prv_getreg(ctrl, RP2350_DMA_CH_AL1_CTRL_OFFSET(channel)) & RP2350_DMA_CTRL_BUSY) != 0U) {
    return -EBUSY;
  }

  if (chan->request > MAX_REQUEST || (chan->config & ~RP2350_DMA_PRIO_MSK) != 0U) {
    return -EINVAL;
  }

  ctrl_val = PBL_FIELD_PREP(RP2350_DMA_CTRL_CHAIN_TO_MASK, channel) |
             PBL_FIELD_PREP(RP2350_DMA_CTRL_TREQ_SEL_MASK, chan->request);
  if ((chan->config & RP2350_DMA_PRIO_HIGH) != 0U) {
    ctrl_val |= RP2350_DMA_CTRL_HIGH_PRIORITY;
  }

  prv_putreg(ctrl, RP2350_DMA_CH_AL1_CTRL_OFFSET(channel), ctrl_val);

  return 0;
}

static int prv_prep_slave_single(const struct pbl_dma_controller *ctrl, uint8_t channel, void *buf,
                                 size_t len, enum pbl_dma_dir dir) {
  const struct pbl_dma_chan_state *state = &ctrl->chans[channel];
  uint32_t al1 = prv_getreg(ctrl, RP2350_DMA_CH_AL1_CTRL_OFFSET(channel));
  uint32_t width;
  uintptr_t read_addr;
  uintptr_t write_addr;
  uint32_t ctrl_trig;

  if ((al1 & RP2350_DMA_CTRL_BUSY) != 0U) {
    return -EBUSY;
  }

  if (dir == PBL_DMA_DEV_TO_MEM) {
    width = state->cfg.src_addr_width;
    read_addr = state->cfg.src_addr;
    write_addr = (uintptr_t)buf;
    ctrl_trig = RP2350_DMA_CTRL_INCR_WRITE;
  } else {
    width = state->cfg.dst_addr_width;
    read_addr = (uintptr_t)buf;
    write_addr = state->cfg.dst_addr;
    ctrl_trig = RP2350_DMA_CTRL_INCR_READ;
  }

  if ((len % width) != 0U || len / width > RP2350_DMA_TRANS_COUNT_COUNT_MASK) {
    return -EINVAL;
  }

  ctrl_trig |= (al1 & (RP2350_DMA_CTRL_TREQ_SEL_MASK | RP2350_DMA_CTRL_HIGH_PRIORITY)) |
               PBL_FIELD_PREP(RP2350_DMA_CTRL_DATA_SIZE_MASK, width >> 1) |
               PBL_FIELD_PREP(RP2350_DMA_CTRL_CHAIN_TO_MASK, channel) | RP2350_DMA_CTRL_EN |
               RP2350_DMA_CTRL_READ_ERROR | RP2350_DMA_CTRL_WRITE_ERROR;

  if (state->callback != nullptr) {
    prv_putreg(ctrl, RP2350_DMA_INTS0_OFFSET, PBL_BIT(channel));
    prv_putreg(ctrl, RP2350_DMA_INTE0_OFFSET + RP2350_REG_ALIAS_SET, PBL_BIT(channel));
  } else {
    ctrl_trig |= RP2350_DMA_CTRL_IRQ_QUIET;
    prv_putreg(ctrl, RP2350_DMA_INTE0_OFFSET + RP2350_REG_ALIAS_CLR, PBL_BIT(channel));
  }

  prv_putreg(ctrl, RP2350_DMA_CH_READ_ADDR_OFFSET(channel), (uint32_t)read_addr);
  prv_putreg(ctrl, RP2350_DMA_CH_WRITE_ADDR_OFFSET(channel), (uint32_t)write_addr);
  prv_putreg(ctrl, RP2350_DMA_CH_TRANS_COUNT_OFFSET(channel), (uint32_t)(len / width));
  prv_putreg(ctrl, RP2350_DMA_CH_CTRL_TRIG_OFFSET(channel), ctrl_trig);

  return 0;
}

static int prv_terminate(const struct pbl_dma_controller *ctrl, uint8_t channel) {
  uint32_t mask = PBL_BIT(channel);

  prv_putreg(ctrl, RP2350_DMA_INTE0_OFFSET + RP2350_REG_ALIAS_CLR, mask);
  // RP2350-E5: clear EN before raising CHAN_ABORT so the channel cannot re-trigger.
  prv_putreg(ctrl, RP2350_DMA_CH_AL1_CTRL_OFFSET(channel) + RP2350_REG_ALIAS_CLR,
             RP2350_DMA_CTRL_EN);
  prv_putreg(ctrl, RP2350_DMA_CHAN_ABORT_OFFSET, mask);
  while ((prv_getreg(ctrl, RP2350_DMA_CH_AL1_CTRL_OFFSET(channel)) & RP2350_DMA_CTRL_BUSY) != 0U) {
  }
  prv_putreg(ctrl, RP2350_DMA_INTS0_OFFSET, mask);

  return 0;
}

static int prv_tx_status(const struct pbl_dma_controller *ctrl, uint8_t channel, size_t *residue) {
  uint32_t ctrl_val = prv_getreg(ctrl, RP2350_DMA_CH_AL1_CTRL_OFFSET(channel));
  uint32_t count = prv_getreg(ctrl, RP2350_DMA_CH_TRANS_COUNT_OFFSET(channel)) &
                   RP2350_DMA_TRANS_COUNT_COUNT_MASK;

  *residue = (size_t)count << PBL_FIELD_GET(RP2350_DMA_CTRL_DATA_SIZE_MASK, ctrl_val);

  return 0;
}

void pbl_dma_rp2350_irq_handler(const struct pbl_dma_rp2350 *dma) {
  const struct pbl_dma_controller *ctrl = &dma->ctrl;
  uint32_t ints = prv_getreg(ctrl, RP2350_DMA_INTS0_OFFSET);

  while (ints != 0U) {
    uint8_t ch = (uint8_t)__builtin_ctz(ints);
    uint32_t mask = PBL_BIT(ch);
    int status = 0;

    ints &= ~mask;
    prv_putreg(ctrl, RP2350_DMA_INTE0_OFFSET + RP2350_REG_ALIAS_CLR, mask);
    prv_putreg(ctrl, RP2350_DMA_INTS0_OFFSET, mask);

    if ((prv_getreg(ctrl, RP2350_DMA_CH_AL1_CTRL_OFFSET(ch)) & RP2350_DMA_CTRL_AHB_ERROR) != 0U) {
      prv_putreg(ctrl, RP2350_DMA_CH_AL1_CTRL_OFFSET(ch) + RP2350_REG_ALIAS_SET,
                 RP2350_DMA_CTRL_READ_ERROR | RP2350_DMA_CTRL_WRITE_ERROR);
      status = -EIO;
    }

    pbl_dma_complete(ctrl, ch, status);
  }
}

const struct pbl_dma_controller_ops pbl_dma_rp2350_ops = {
  .slave_config = prv_slave_config,
  .prep_slave_single = prv_prep_slave_single,
  .terminate = prv_terminate,
  .tx_status = prv_tx_status,
};

#include PBL_DT_INSTANCES(raspberrypi_rp2350_dma)
