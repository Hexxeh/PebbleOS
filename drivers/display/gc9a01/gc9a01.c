/* SPDX-FileCopyrightText: 2026 Core Devices LLC */
/* SPDX-License-Identifier: Apache-2.0 */

#include <errno.h>
#include <stdint.h>

#include <pbl/devicetree.h>
#include <pbl/drivers/display/gc9a01.h>
#include <pbl/drivers/mipi_dcs.h>
#include <pbl/kernel/delay.h>
#include <pbl/kernel/work.h>
#include <pbl/util/math.h>
#include <pbl/util/misc.h>
#include <pbl/util/size.h>

#define GC9A01_RESET_MS      10U
#define GC9A01_RESET_WAITMS  120U
#define GC9A01_SLEEP_OUT_MS  120U
#define GC9A01_DISPLAY_ON_MS 20U
#define GC9A01_SLEEP_IN_MS   120U

#define GC9A01_CMD_INVON  0x21U
#define GC9A01_CMD_RAMWRC 0x3CU

#define GC9A01_COLMOD_RGB565 0x05U

// MADCTL orientation presets (all with BGR color filter bit 0x08)
#define GC9A01_MADCTL_0   0x08U
#define GC9A01_MADCTL_90  0x68U
#define GC9A01_MADCTL_180 0xC8U
#define GC9A01_MADCTL_270 0xA8U

#define GC9A01_CLEAR_BATCH 16U

struct prv_init_cmd {
  uint8_t cmd;
  uint8_t len;
  uint8_t data[12];
};

// Panel bring-up register sequence per the GalaxyCore GC9A01A datasheet / reference init.
static const struct prv_init_cmd s_init_seq[] = {
  {0xEFU, 0U, {}},
  {0xEBU, 1U, {0x14U}},
  {0xFEU, 0U, {}},
  {0xEFU, 0U, {}},
  {0xEBU, 1U, {0x14U}},
  {0x84U, 1U, {0x40U}},
  {0x85U, 1U, {0xFFU}},
  {0x86U, 1U, {0xFFU}},
  {0x87U, 1U, {0xFFU}},
  {0x88U, 1U, {0x0AU}},
  {0x89U, 1U, {0x21U}},
  {0x8AU, 1U, {0x00U}},
  {0x8BU, 1U, {0x80U}},
  {0x8CU, 1U, {0x01U}},
  {0x8DU, 1U, {0x01U}},
  {0x8EU, 1U, {0xFFU}},
  {0x8FU, 1U, {0xFFU}},
  {0xB6U, 2U, {0x00U, 0x20U}},
  {PBL_MIPI_DCS_SET_PIXEL_FORMAT, 1U, {GC9A01_COLMOD_RGB565}},
  {0x90U, 4U, {0x08U, 0x08U, 0x08U, 0x08U}},
  {0xBDU, 1U, {0x06U}},
  {0xBCU, 1U, {0x00U}},
  {0xFFU, 3U, {0x60U, 0x01U, 0x04U}},
  {0xC3U, 1U, {0x13U}},
  {0xC4U, 1U, {0x13U}},
  {0xC9U, 1U, {0x22U}},
  {0xBEU, 1U, {0x11U}},
  {0xE1U, 2U, {0x10U, 0x0EU}},
  {0xDFU, 3U, {0x21U, 0x0CU, 0x02U}},
  {0xF0U, 6U, {0x45U, 0x09U, 0x08U, 0x08U, 0x26U, 0x2AU}},
  {0xF1U, 6U, {0x43U, 0x70U, 0x72U, 0x36U, 0x37U, 0x6FU}},
  {0xF2U, 6U, {0x45U, 0x09U, 0x08U, 0x08U, 0x26U, 0x2AU}},
  {0xF3U, 6U, {0x43U, 0x70U, 0x72U, 0x36U, 0x37U, 0x6FU}},
  {0xEDU, 2U, {0x1BU, 0x0BU}},
  {0xAEU, 1U, {0x77U}},
  {0xCDU, 1U, {0x63U}},
  {0x70U, 9U, {0x07U, 0x07U, 0x04U, 0x0EU, 0x0FU, 0x09U, 0x07U, 0x08U, 0x03U}},
  {0xE8U, 1U, {0x34U}},
  {0x62U,
   12U,
   {0x18U, 0x0DU, 0x71U, 0xEDU, 0x70U, 0x70U, 0x18U, 0x0FU, 0x71U, 0xEFU, 0x70U, 0x70U}},
  {0x63U,
   12U,
   {0x18U, 0x11U, 0x71U, 0xF1U, 0x70U, 0x70U, 0x18U, 0x13U, 0x71U, 0xF3U, 0x70U, 0x70U}},
  {0x64U, 7U, {0x28U, 0x29U, 0xF1U, 0x01U, 0xF1U, 0x00U, 0x07U}},
  {0x66U, 10U, {0x3CU, 0x00U, 0xCDU, 0x67U, 0x45U, 0x45U, 0x10U, 0x00U, 0x00U, 0x00U}},
  {0x67U, 10U, {0x00U, 0x3CU, 0x00U, 0x00U, 0x00U, 0x01U, 0x54U, 0x10U, 0x32U, 0x98U}},
  {0x74U, 7U, {0x10U, 0x85U, 0x80U, 0x00U, 0x00U, 0x4EU, 0x00U}},
  {0x98U, 2U, {0x3EU, 0x07U}},
  {PBL_MIPI_DCS_SET_TEAR_ON, 0U, {}},
  {GC9A01_CMD_INVON, 0U, {}},
};

static const uint8_t s_zero_row[PBL_DISPLAY_GC9A01_MAX_WIDTH * 2U];

static const struct pbl_display_gc9a01 *prv_gc9a01(const struct pbl_display *disp) {
  return PBL_CONTAINER_OF(disp, const struct pbl_display_gc9a01, disp);
}

static int prv_write_cmd(const struct pbl_display_gc9a01 *gc, uint8_t cmd, const uint8_t *data,
                         size_t len) {
  int ret;

  ret = pbl_gpio_set(&gc->dc, false);
  if (ret == 0) {
    ret = pbl_spi_write(&gc->spi, &cmd, sizeof(cmd));
  }
  if (ret != 0 || data == nullptr || len == 0U) {
    return ret;
  }

  ret = pbl_gpio_set(&gc->dc, true);
  if (ret == 0) {
    ret = pbl_spi_write(&gc->spi, data, len);
  }

  return ret;
}

static int prv_set_window(const struct pbl_display_gc9a01 *gc, uint16_t x0, uint16_t y0,
                          uint16_t x1, uint16_t y1) {
  const uint8_t cols[] = {
    (uint8_t)(x0 >> 8),
    (uint8_t)x0,
    (uint8_t)(x1 >> 8),
    (uint8_t)x1,
  };
  const uint8_t rows[] = {
    (uint8_t)(y0 >> 8),
    (uint8_t)y0,
    (uint8_t)(y1 >> 8),
    (uint8_t)y1,
  };
  int ret;

  ret = prv_write_cmd(gc, PBL_MIPI_DCS_SET_COLUMN_ADDRESS, cols, sizeof(cols));
  if (ret != 0) {
    return ret;
  }

  return prv_write_cmd(gc, PBL_MIPI_DCS_SET_PAGE_ADDRESS, rows, sizeof(rows));
}

#ifdef CONFIG_DISPLAY_GC9A01_FORMAT_ARGB2222
// Pre-byteswapped RGB565 wire values indexed by RGB222 (bits 5..0 of ARGB2222).
#define GC9A01_RGB565(r, g, b) \
  ((uint16_t)(((((r) * 31U) / 3U) << 11) | ((((g) * 63U) / 3U) << 5) | (((b) * 31U) / 3U)))
#define GC9A01_BE565_PX(i)                                                       \
  ((uint16_t)((GC9A01_RGB565(((i) >> 4) & 3U, ((i) >> 2) & 3U, (i) & 3U) >> 8) | \
              ((GC9A01_RGB565(((i) >> 4) & 3U, ((i) >> 2) & 3U, (i) & 3U) & 0xFFU) << 8)))
#define GC9A01_BE565_ROW4(base)                                                             \
  GC9A01_BE565_PX((base) + 0U), GC9A01_BE565_PX((base) + 1U), GC9A01_BE565_PX((base) + 2U), \
      GC9A01_BE565_PX((base) + 3U)
#define GC9A01_BE565_ROW16(base)                                                                  \
  GC9A01_BE565_ROW4((base) + 0U), GC9A01_BE565_ROW4((base) + 4U), GC9A01_BE565_ROW4((base) + 8U), \
      GC9A01_BE565_ROW4((base) + 12U)

static const uint16_t s_rgb222_lut[64] = {
  GC9A01_BE565_ROW16(0U),
  GC9A01_BE565_ROW16(16U),
  GC9A01_BE565_ROW16(32U),
  GC9A01_BE565_ROW16(48U),
};

static uint16_t prv_chunk_rows(const struct pbl_display_gc9a01 *gc, uint16_t y, uint16_t y1) {
  return PBL_MIN(gc->chunk_rows, (uint16_t)(y1 - y + 1U));
}

static void prv_convert_chunk(const struct pbl_display_gc9a01 *gc, uint16_t *dst, uint16_t y0,
                              uint16_t rows) {
  const struct pbl_display_gc9a01_state *state = gc->state;
  uint16_t width = gc->disp.props.width;

  for (uint16_t r = 0U; r < rows; r++) {
    const uint8_t *src = &state->fb[(uint32_t)(y0 + r) * state->pitch];

    for (uint16_t x = 0U; x < width; x++) {
      *dst++ = s_rgb222_lut[src[x] & 0x3FU];
    }
  }
}

static void prv_spi_done(int status, void *arg) {
  struct pbl_display_gc9a01_state *state = arg;

  if (state->next_rows == 0U) {
    pbl_display_complete(&state->gc9a01->disp, status);
    return;
  }

  state->status = status;
  (void)pbl_work_submit_boosted(&pbl_sys_workq, &state->work);
}

static void prv_work_handler(struct pbl_work *work) {
  struct pbl_display_gc9a01_state *state =
      PBL_CONTAINER_OF(work, struct pbl_display_gc9a01_state, work);
  const struct pbl_display_gc9a01 *gc = state->gc9a01;
  uint16_t width = gc->disp.props.width;

  if (state->status != 0 || state->next_rows == 0U) {
    pbl_display_complete(&gc->disp, state->status);
    return;
  }

  uint8_t send_buf = state->next_buf;
  uint16_t send_rows = state->next_rows;
  uint8_t fill_buf = send_buf ^ 1U;
  uint16_t fill_y = state->next_y;
  uint16_t fill_rows = (fill_y <= state->y1) ? prv_chunk_rows(gc, fill_y, state->y1) : 0U;
  int ret;

  state->next_buf = fill_buf;
  state->next_rows = fill_rows;
  state->next_y = (uint16_t)(fill_y + fill_rows);

  ret = prv_write_cmd(gc, GC9A01_CMD_RAMWRC, nullptr, 0U);
  if (ret == 0) {
    ret = pbl_gpio_set(&gc->dc, true);
  }
  if (ret == 0) {
    state->xfer = (struct pbl_spi_xfer){
      .tx_buf = gc->tx_buf[send_buf],
      .len = (uint32_t)send_rows * width * 2U,
    };
    ret = pbl_spi_transfer_async(&gc->spi, &state->xfer, 1U, prv_spi_done, state);
  }
  if (ret != 0) {
    pbl_display_complete(&gc->disp, ret);
    return;
  }

  // Prepare the alternate buffer while SPI/DMA streams send_buf; pbl_sys_workq is
  // single-threaded so the next work item cannot run until this returns.
  if (fill_rows > 0U) {
    prv_convert_chunk(gc, gc->tx_buf[fill_buf], fill_y, fill_rows);
  }
}
#else
// GC9A01 expects big-endian RGB565; swap pixels in place for transfer and restore afterward.
static void prv_swap_row(uint8_t *row, uint16_t width) {
  uint16_t *px = (uint16_t *)row;

  for (uint16_t x = 0U; x < width; x++) {
    px[x] = __builtin_bswap16(px[x]);
  }
}

static void prv_swap_rows(uint8_t *fb, uint32_t pitch, uint16_t width, uint16_t y0, uint16_t y1) {
  for (uint16_t y = y0; y <= y1; y++) {
    prv_swap_row(&fb[y * pitch], width);
  }
}

static void prv_spi_done(int status, void *arg) {
  struct pbl_display_gc9a01_state *state = arg;

  state->status = status;
  (void)pbl_work_submit_boosted(&pbl_sys_workq, &state->work);
}

static void prv_work_handler(struct pbl_work *work) {
  struct pbl_display_gc9a01_state *state =
      PBL_CONTAINER_OF(work, struct pbl_display_gc9a01_state, work);
  const struct pbl_display_gc9a01 *gc = state->gc9a01;
  uint16_t width = gc->disp.props.width;
  uint32_t row_bytes = (uint32_t)width * 2U;

  if (state->contiguous) {
    prv_swap_rows(state->fb, state->pitch, width, state->y0, state->y1);
    pbl_display_complete(&gc->disp, state->status);
    return;
  }

  prv_swap_row(&state->fb[state->cur_y * state->pitch], width);

  if (state->status == 0 && ++state->cur_y <= state->y1) {
    uint8_t *next_row = &state->fb[state->cur_y * state->pitch];
    int ret;

    prv_swap_row(next_row, width);
    ret = prv_write_cmd(gc, GC9A01_CMD_RAMWRC, nullptr, 0U);
    if (ret == 0) {
      ret = pbl_gpio_set(&gc->dc, true);
    }
    if (ret == 0) {
      state->xfer = (struct pbl_spi_xfer){.tx_buf = next_row, .len = row_bytes};
      ret = pbl_spi_transfer_async(&gc->spi, &state->xfer, 1U, prv_spi_done, state);
    }
    if (ret == 0) {
      return;
    }

    prv_swap_row(next_row, width);
    state->status = ret;
  }

  pbl_display_complete(&gc->disp, state->status);
}
#endif

static int prv_init(const struct pbl_display *disp) {
  const struct pbl_display_gc9a01 *gc = prv_gc9a01(disp);
  int ret;

  if (pbl_device_init(&gc->spi.bus->dev) != 0 || pbl_device_init(&gc->dc.port->dev) != 0 ||
      pbl_device_init(&gc->reset.port->dev) != 0) {
    return -ENODEV;
  }

  ret = pbl_spi_setup(&gc->spi);
  if (ret != 0) {
    return ret;
  }

  ret = pbl_gpio_configure(&gc->dc, PBL_GPIO_OUTPUT_HIGH);
  if (ret == 0) {
    ret = pbl_gpio_configure(&gc->reset, PBL_GPIO_OUTPUT_ACTIVE);
  }
  if (ret != 0) {
    return ret;
  }

  gc->state->gc9a01 = gc;
  pbl_work_init(&gc->state->work, prv_work_handler);

  pbl_sleep_ms(GC9A01_RESET_MS);
  ret = pbl_gpio_set(&gc->reset, false);
  if (ret != 0) {
    return ret;
  }
  pbl_sleep_ms(GC9A01_RESET_WAITMS);

  ret = prv_write_cmd(gc, PBL_MIPI_DCS_SOFT_RESET, nullptr, 0U);
  if (ret != 0) {
    return ret;
  }
  pbl_sleep_ms(GC9A01_RESET_WAITMS);

  for (size_t i = 0U; i < PBL_ARRAY_SIZE(s_init_seq); i++) {
    const struct prv_init_cmd *step = &s_init_seq[i];

    ret = prv_write_cmd(gc, step->cmd, step->len > 0U ? step->data : nullptr, step->len);
    if (ret != 0) {
      return ret;
    }
  }

  ret = prv_write_cmd(gc, PBL_MIPI_DCS_EXIT_SLEEP_MODE, nullptr, 0U);
  if (ret != 0) {
    return ret;
  }
  pbl_sleep_ms(GC9A01_SLEEP_OUT_MS);

  ret = prv_write_cmd(gc, PBL_MIPI_DCS_SET_DISPLAY_ON, nullptr, 0U);
  if (ret != 0) {
    return ret;
  }
  pbl_sleep_ms(GC9A01_DISPLAY_ON_MS);

  return 0;
}

static int prv_enable(const struct pbl_display *disp) {
  const struct pbl_display_gc9a01 *gc = prv_gc9a01(disp);
  int ret;

  ret = prv_write_cmd(gc, PBL_MIPI_DCS_EXIT_SLEEP_MODE, nullptr, 0U);
  if (ret != 0) {
    return ret;
  }
  pbl_sleep_ms(GC9A01_SLEEP_OUT_MS);

  ret = prv_write_cmd(gc, PBL_MIPI_DCS_SET_DISPLAY_ON, nullptr, 0U);
  if (ret != 0) {
    return ret;
  }
  pbl_sleep_ms(GC9A01_DISPLAY_ON_MS);

  return 0;
}

static int prv_disable(const struct pbl_display *disp) {
  const struct pbl_display_gc9a01 *gc = prv_gc9a01(disp);
  int ret;

  ret = prv_write_cmd(gc, PBL_MIPI_DCS_SET_DISPLAY_OFF, nullptr, 0U);
  if (ret != 0) {
    return ret;
  }

  ret = prv_write_cmd(gc, PBL_MIPI_DCS_ENTER_SLEEP_MODE, nullptr, 0U);
  if (ret != 0) {
    return ret;
  }
  pbl_sleep_ms(GC9A01_SLEEP_IN_MS);

  return 0;
}

static int prv_set_rotated(const struct pbl_display *disp, bool rotated) {
  const struct pbl_display_gc9a01 *gc = prv_gc9a01(disp);
  uint8_t madctl;

  if (gc->mount_rotation == 90U || gc->mount_rotation == 270U) {
    madctl = rotated ? GC9A01_MADCTL_270 : GC9A01_MADCTL_90;
  } else {
    madctl = rotated ? GC9A01_MADCTL_180 : GC9A01_MADCTL_0;
  }

  gc->state->rotated = rotated;

  return prv_write_cmd(gc, PBL_MIPI_DCS_SET_ADDRESS_MODE, &madctl, sizeof(madctl));
}

static int prv_update(const struct pbl_display *disp, const struct pbl_display_buffer *buf,
                      uint16_t y0, uint16_t y1) {
  const struct pbl_display_gc9a01 *gc = prv_gc9a01(disp);
  struct pbl_display_gc9a01_state *state = gc->state;
  uint16_t width = disp->props.width;
#ifdef CONFIG_DISPLAY_GC9A01_FORMAT_ARGB2222
  uint32_t min_pitch = width;
#else
  uint32_t min_pitch = (uint32_t)width * 2U;
#endif
  int ret;

  if (buf->pitch < min_pitch) {
    return -EINVAL;
  }

  ret = prv_set_window(gc, gc->x_offset, (uint16_t)(gc->y_offset + y0),
                       (uint16_t)(gc->x_offset + width - 1U), (uint16_t)(gc->y_offset + y1));
  if (ret == 0) {
    ret = prv_write_cmd(gc, PBL_MIPI_DCS_WRITE_MEMORY_START, nullptr, 0U);
  }
  if (ret == 0) {
    ret = pbl_gpio_set(&gc->dc, true);
  }
  if (ret != 0) {
    return ret;
  }

  state->fb = buf->data;
  state->pitch = buf->pitch;
  state->y0 = y0;
  state->y1 = y1;

#ifdef CONFIG_DISPLAY_GC9A01_FORMAT_ARGB2222
  uint16_t rows0 = prv_chunk_rows(gc, y0, y1);
  uint16_t y_next = (uint16_t)(y0 + rows0);

  prv_convert_chunk(gc, gc->tx_buf[0], y0, rows0);
  if (y_next <= y1) {
    uint16_t rows1 = prv_chunk_rows(gc, y_next, y1);

    prv_convert_chunk(gc, gc->tx_buf[1], y_next, rows1);
    state->next_buf = 1U;
    state->next_rows = rows1;
    state->next_y = (uint16_t)(y_next + rows1);
  } else {
    state->next_buf = 1U;
    state->next_rows = 0U;
    state->next_y = (uint16_t)(y1 + 1U);
  }

  state->xfer = (struct pbl_spi_xfer){
    .tx_buf = gc->tx_buf[0],
    .len = (uint32_t)rows0 * width * 2U,
  };
  return pbl_spi_transfer_async(&gc->spi, &state->xfer, 1U, prv_spi_done, state);
#else
  state->cur_y = y0;
  state->contiguous = buf->pitch == min_pitch;

  if (state->contiguous) {
    prv_swap_rows(buf->data, buf->pitch, width, y0, y1);
    state->xfer = (struct pbl_spi_xfer){
      .tx_buf = &buf->data[y0 * buf->pitch],
      .len = (uint32_t)(y1 - y0 + 1U) * buf->pitch,
    };
  } else {
    uint8_t *row = &buf->data[y0 * buf->pitch];

    prv_swap_row(row, width);
    state->xfer = (struct pbl_spi_xfer){.tx_buf = row, .len = min_pitch};
  }

  ret = pbl_spi_transfer_async(&gc->spi, &state->xfer, 1U, prv_spi_done, state);
  if (ret != 0) {
    if (state->contiguous) {
      prv_swap_rows(buf->data, buf->pitch, width, y0, y1);
    } else {
      prv_swap_row(&buf->data[y0 * buf->pitch], width);
    }
  }

  return ret;
#endif
}

static int prv_clear(const struct pbl_display *disp) {
  const struct pbl_display_gc9a01 *gc = prv_gc9a01(disp);
  struct pbl_spi_xfer xfers[GC9A01_CLEAR_BATCH];
  uint16_t width = disp->props.width;
  uint16_t height = disp->props.height;
  uint32_t row_bytes = (uint32_t)width * 2U;
  int ret;

  for (size_t i = 0U; i < PBL_ARRAY_SIZE(xfers); i++) {
    xfers[i] = (struct pbl_spi_xfer){.tx_buf = s_zero_row, .len = row_bytes};
  }

  ret = prv_set_window(gc, gc->x_offset, gc->y_offset, (uint16_t)(gc->x_offset + width - 1U),
                       (uint16_t)(gc->y_offset + height - 1U));
  if (ret != 0) {
    return ret;
  }

  for (uint16_t y = 0U; y < height; y += GC9A01_CLEAR_BATCH) {
    size_t rem = (size_t)(height - y);
    size_t batch = (rem < GC9A01_CLEAR_BATCH) ? rem : GC9A01_CLEAR_BATCH;
    uint8_t cmd = (y == 0U) ? PBL_MIPI_DCS_WRITE_MEMORY_START : GC9A01_CMD_RAMWRC;

    ret = prv_write_cmd(gc, cmd, nullptr, 0U);
    if (ret == 0) {
      ret = pbl_gpio_set(&gc->dc, true);
    }
    if (ret == 0) {
      ret = pbl_spi_transfer(&gc->spi, xfers, batch);
    }
    if (ret != 0) {
      return ret;
    }
  }

  return 0;
}

const struct pbl_display_ops pbl_display_gc9a01_ops = {
  .init = prv_init,
  .enable = prv_enable,
  .disable = prv_disable,
  .set_rotated = prv_set_rotated,
  .update = prv_update,
  .clear = prv_clear,
};

#include PBL_DT_INSTANCES(galaxycore_gc9a01)
