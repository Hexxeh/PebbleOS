/* SPDX-FileCopyrightText: 2026 Core Devices LLC */
/* SPDX-License-Identifier: Apache-2.0 */

#include <errno.h>

#include <pbl/devicetree.h>
#include <pbl/drivers/gpio/rp2350.h>
#include <pbl/kernel/irq.h>
#include <pbl/kernel/mmio.h>
#include <pbl/util/bits.h>
#include <pbl/util/math.h>
#include <pbl/util/misc.h>

#include <hardware/rp2350_io_bank0.h>
#include <hardware/rp2350_pads_bank0.h>
#include <hardware/rp2350_reg.h>
#include <hardware/rp2350_sio.h>

static const struct pbl_gpio_rp2350 *prv_port(const struct pbl_gpio_port *port) {
  return PBL_CONTAINER_OF(port, const struct pbl_gpio_rp2350, port);
}

static const struct pbl_gpio_rp2350 *prv_intc_port(const struct pbl_intc *intc) {
  return PBL_CONTAINER_OF(intc, const struct pbl_gpio_rp2350_intc, intc)->port;
}

static inline void prv_sio_write(const struct pbl_gpio_rp2350 *gpio, uint32_t lo_off,
                                 uint32_t hi_off, uint8_t pin) {
  if (pin < 32U) {
    pbl_writel(PBL_BIT(pin), gpio->sio + lo_off);
  } else {
    pbl_writel(PBL_BIT(pin - 32U), gpio->sio + hi_off);
  }
}

static int prv_configure(const struct pbl_gpio_port *port, uint8_t pin, uint32_t flags) {
  const struct pbl_gpio_rp2350 *gpio = prv_port(port);
  uint32_t pad = PADS_BANK0_GPIO_SCHMITT |
                 PBL_FIELD_PREP(PADS_BANK0_GPIO_DRIVE_MASK, PADS_BANK0_GPIO_DRIVE_4MA) |
                 PADS_BANK0_GPIO_IE;

  if ((flags & (PBL_GPIO_INPUT | PBL_GPIO_OUTPUT)) == 0U) {
    return -EINVAL;
  }

  if ((flags & PBL_GPIO_PULL_UP) != 0U) {
    pad |= PADS_BANK0_GPIO_PUE;
  } else if ((flags & PBL_GPIO_PULL_DOWN) != 0U) {
    pad |= PADS_BANK0_GPIO_PDE;
  }

  if ((flags & PBL_GPIO_OUTPUT) != 0U && (flags & PBL_GPIO_OPEN_DRAIN) != 0U) {
    gpio->state->open_drain |= 1ULL << pin;
    prv_sio_write(gpio, RP2350_SIO_GPIO_OUT_CLR_OFFSET, RP2350_SIO_GPIO_HI_OUT_CLR, pin);
    if ((flags & PBL_GPIO_OUTPUT_INIT_HIGH) != 0U) {
      prv_sio_write(gpio, RP2350_SIO_GPIO_OE_CLR_OFFSET, RP2350_SIO_GPIO_HI_OE_CLR, pin);
    } else if ((flags & PBL_GPIO_OUTPUT_INIT_LOW) != 0U) {
      prv_sio_write(gpio, RP2350_SIO_GPIO_OE_SET_OFFSET, RP2350_SIO_GPIO_HI_OE_SET, pin);
    }
  } else if ((flags & PBL_GPIO_OUTPUT) != 0U) {
    gpio->state->open_drain &= ~(1ULL << pin);
    if ((flags & PBL_GPIO_OUTPUT_INIT_HIGH) != 0U) {
      prv_sio_write(gpio, RP2350_SIO_GPIO_OUT_SET_OFFSET, RP2350_SIO_GPIO_HI_OUT_SET, pin);
    } else if ((flags & PBL_GPIO_OUTPUT_INIT_LOW) != 0U) {
      prv_sio_write(gpio, RP2350_SIO_GPIO_OUT_CLR_OFFSET, RP2350_SIO_GPIO_HI_OUT_CLR, pin);
    }
    prv_sio_write(gpio, RP2350_SIO_GPIO_OE_SET_OFFSET, RP2350_SIO_GPIO_HI_OE_SET, pin);
  } else {
    gpio->state->open_drain &= ~(1ULL << pin);
    prv_sio_write(gpio, RP2350_SIO_GPIO_OE_CLR_OFFSET, RP2350_SIO_GPIO_HI_OE_CLR, pin);
    pad |= PADS_BANK0_GPIO_OD;
  }

  // Clear pad isolation first, then switch IO_BANK0 function to SIO.
  pbl_writel(pad, gpio->pads + RP2350_PADS_BANK0_GPIO_OFFSET(pin));
  pbl_modifyl(IO_BANK0_GPIO_CTRL_FUNCSEL_MASK,
              PBL_FIELD_PREP(IO_BANK0_GPIO_CTRL_FUNCSEL_MASK, IO_BANK0_GPIO_CTRL_FUNCSEL_SIO),
              gpio->io + RP2350_IO_BANK0_GPIO_CTRL_OFFSET(pin));

  return 0;
}

static int prv_get(const struct pbl_gpio_port *port, uint8_t pin) {
  const struct pbl_gpio_rp2350 *gpio = prv_port(port);

  if (pin < 32U) {
    return (pbl_readl(gpio->sio + RP2350_SIO_GPIO_IN_OFFSET) & PBL_BIT(pin)) != 0U;
  }

  return (pbl_readl(gpio->sio + RP2350_SIO_GPIO_HI_IN_OFFSET) & PBL_BIT(pin - 32U)) != 0U;
}

static int prv_set(const struct pbl_gpio_port *port, uint8_t pin, bool level) {
  const struct pbl_gpio_rp2350 *gpio = prv_port(port);

  if ((gpio->state->open_drain & (1ULL << pin)) != 0ULL) {
    if (level) {
      prv_sio_write(gpio, RP2350_SIO_GPIO_OE_CLR_OFFSET, RP2350_SIO_GPIO_HI_OE_CLR, pin);
    } else {
      prv_sio_write(gpio, RP2350_SIO_GPIO_OE_SET_OFFSET, RP2350_SIO_GPIO_HI_OE_SET, pin);
    }
  } else if (level) {
    prv_sio_write(gpio, RP2350_SIO_GPIO_OUT_SET_OFFSET, RP2350_SIO_GPIO_HI_OUT_SET, pin);
  } else {
    prv_sio_write(gpio, RP2350_SIO_GPIO_OUT_CLR_OFFSET, RP2350_SIO_GPIO_HI_OUT_CLR, pin);
  }

  return 0;
}

const struct pbl_gpio_port_ops pbl_gpio_rp2350_port_ops = {
  .configure = prv_configure,
  .get = prv_get,
  .set = prv_set,
};

static int prv_intc_configure(const struct pbl_intc *intc, uint32_t hwirq, uint32_t type) {
  const struct pbl_gpio_rp2350 *gpio = prv_intc_port(intc);
  uint8_t events = 0U;

  switch (type) {
    case PBL_IRQ_TYPE_EDGE_RISING:
      events = IO_BANK0_INT_EDGE_HIGH;
      break;
    case PBL_IRQ_TYPE_EDGE_FALLING:
      events = IO_BANK0_INT_EDGE_LOW;
      break;
    case PBL_IRQ_TYPE_EDGE_BOTH:
      events = IO_BANK0_INT_EDGES;
      break;
    case PBL_IRQ_TYPE_LEVEL_HIGH:
      events = IO_BANK0_INT_LEVEL_HIGH;
      break;
    case PBL_IRQ_TYPE_LEVEL_LOW:
      events = IO_BANK0_INT_LEVEL_LOW;
      break;
    default:
      return -ENOTSUP;
  }

  gpio->state->irq_events[hwirq] = events;

  return 0;
}

static int prv_intc_enable(const struct pbl_intc *intc, uint32_t hwirq) {
  const struct pbl_gpio_rp2350 *gpio = prv_intc_port(intc);
  uint32_t reg = hwirq / 8U;
  uint32_t shift = IO_BANK0_INT_SHIFT(hwirq);
  uint32_t events = gpio->state->irq_events[hwirq];

  if (events == 0U) {
    return -EINVAL;
  }

  pbl_writel(IO_BANK0_INT_EDGES << shift, gpio->io + RP2350_IO_BANK0_INTR_OFFSET(reg));
  pbl_writel(events << shift,
             gpio->io + RP2350_REG_ALIAS_SET + RP2350_IO_BANK0_PROC0_INTE_OFFSET(reg));

  return 0;
}

static int prv_intc_disable(const struct pbl_intc *intc, uint32_t hwirq) {
  const struct pbl_gpio_rp2350 *gpio = prv_intc_port(intc);
  uint32_t reg = hwirq / 8U;
  uint32_t shift = IO_BANK0_INT_SHIFT(hwirq);

  pbl_writel(IO_BANK0_INT_ALL << shift,
             gpio->io + RP2350_REG_ALIAS_CLR + RP2350_IO_BANK0_PROC0_INTE_OFFSET(reg));

  return 0;
}

const struct pbl_intc_ops pbl_gpio_rp2350_intc_ops = {
  .configure = prv_intc_configure,
  .enable = prv_intc_enable,
  .disable = prv_intc_disable,
};

void pbl_gpio_rp2350_irq_handler(const struct pbl_gpio_rp2350 *gpio) {
  uint32_t num_regs = PBL_DIV_ROUND_UP(gpio->port.num_pins, 8U);

  for (uint32_t reg = 0U; reg < num_regs; reg++) {
    uint32_t status = pbl_readl(gpio->io + RP2350_IO_BANK0_PROC0_INTS_OFFSET(reg));

    while (status != 0U) {
      uint32_t pin_in_reg = (uint32_t)__builtin_ctz(status) / 4U;
      uint32_t shift = pin_in_reg * 4U;
      uint32_t events = (status >> shift) & IO_BANK0_INT_ALL;

      pbl_writel((events & IO_BANK0_INT_EDGES) << shift,
                 gpio->io + RP2350_IO_BANK0_INTR_OFFSET(reg));
      status &= ~(IO_BANK0_INT_ALL << shift);

      pbl_intc_dispatch(gpio->port.intc, (reg * 8U) + pin_in_reg);
    }
  }
}

int pbl_gpio_rp2350_init(const struct pbl_device *dev) {
  const struct pbl_gpio_rp2350 *gpio =
      prv_port(PBL_CONTAINER_OF(dev, const struct pbl_gpio_port, dev));
  int ret;

  if (gpio->port.num_pins > PBL_GPIO_RP2350_MAX_PINS) {
    return -EINVAL;
  }

  ret = pbl_device_init(&gpio->rst_io.ctrl->dev);
  if (ret != 0) {
    return ret;
  }

  ret = pbl_device_init(&gpio->rst_pads.ctrl->dev);
  if (ret != 0) {
    return ret;
  }

  // Deassert only so early-console pinmux configured via pinctrl stays intact.
  ret = pbl_reset_deassert(&gpio->rst_io);
  if (ret != 0) {
    return ret;
  }

  ret = pbl_reset_deassert(&gpio->rst_pads);
  if (ret != 0) {
    return ret;
  }

  for (uint32_t reg = 0U; reg < PBL_DIV_ROUND_UP(gpio->port.num_pins, 8U); reg++) {
    pbl_writel(0U, gpio->io + RP2350_IO_BANK0_PROC0_INTE_OFFSET(reg));
  }

  pbl_irq_enable(gpio->irq);

  return 0;
}

#include PBL_DT_INSTANCES(raspberrypi_rp2350_gpio)
