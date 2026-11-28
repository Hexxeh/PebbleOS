/* SPDX-FileCopyrightText: 2026 Core Devices LLC */
/* SPDX-License-Identifier: Apache-2.0 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <pbl/drivers/display.h>
#include <pbl/drivers/gpio.h>
#include <pbl/drivers/spi.h>
#include <pbl/kernel/work.h>
#include <pbl/util/size.h>

/**
 * @defgroup drivers_display_gc9a01 GalaxyCore GC9A01 display
 * @ingroup drivers_display
 * @brief @ref drivers_display driver for TFT panels on the GalaxyCore GC9A01 controller over
 * 4-wire SPI.
 * @{
 */

/** @brief Maximum controller GRAM width, in pixels. */
#define PBL_DISPLAY_GC9A01_MAX_WIDTH 240U
/** @brief Maximum controller GRAM height, in pixels. */
#define PBL_DISPLAY_GC9A01_MAX_HEIGHT 240U

/** @cond INTERNAL_HIDDEN */
#ifdef CONFIG_DISPLAY_GC9A01_FORMAT_RGB565
#define PBL_DISPLAY_GC9A01_FORMAT PBL_DISPLAY_FORMAT_RGB565
#else
#define PBL_DISPLAY_GC9A01_FORMAT PBL_DISPLAY_FORMAT_ARGB2222
#endif
/** @endcond */

struct pbl_display_gc9a01;

/** @cond INTERNAL_HIDDEN */
struct pbl_display_gc9a01_state {
  struct pbl_work work;
  const struct pbl_display_gc9a01 *gc9a01;
  struct pbl_spi_xfer xfer;
  uint8_t *fb;
  uint32_t pitch;
  uint16_t y0;
  uint16_t y1;
#ifdef CONFIG_DISPLAY_GC9A01_FORMAT_ARGB2222
  uint16_t next_y;
  uint16_t next_rows;
  uint8_t next_buf;
#else
  uint16_t cur_y;
  bool contiguous;
#endif
  int status;
  bool rotated;
};
/** @endcond */

/** @brief GalaxyCore GC9A01 display. */
struct pbl_display_gc9a01 {
  /** Display. */
  struct pbl_display disp;
  /** Driver runtime state. */
  struct pbl_display_gc9a01_state *state;
  /** SPI device. */
  struct pbl_spi_dev spi;
  /** Data/Command GPIO (low = command, high = data). */
  struct pbl_gpio dc;
  /** Reset GPIO. */
  struct pbl_gpio reset;
#ifdef CONFIG_DISPLAY_GC9A01_FORMAT_ARGB2222
  /** Ping-pong RGB565 line staging buffers for SPI/DMA transfer. */
  uint16_t *tx_buf[2];
  /** Rows per staging buffer. */
  uint16_t chunk_rows;
#endif
  /** Panel mounting rotation, in degrees (0, 90, 180 or 270). */
  uint16_t mount_rotation;
  /** Horizontal GRAM offset, in pixels. */
  uint16_t x_offset;
  /** Vertical GRAM offset, in pixels. */
  uint16_t y_offset;
};

/** @cond INTERNAL_HIDDEN */
extern const struct pbl_display_ops pbl_display_gc9a01_ops;

#ifdef CONFIG_DISPLAY_GC9A01_FORMAT_ARGB2222
#define PBL_DISPLAY_GC9A01_TX_BUF_DEFINE(sym, _width) \
  static uint16_t sym##_tx_buf[2][CONFIG_DISPLAY_GC9A01_CHUNK_ROWS * (_width)]
#define PBL_DISPLAY_GC9A01_TX_BUF_INIT(sym) \
  .tx_buf = {sym##_tx_buf[0], sym##_tx_buf[1]}, .chunk_rows = CONFIG_DISPLAY_GC9A01_CHUNK_ROWS,
#else
#define PBL_DISPLAY_GC9A01_TX_BUF_DEFINE(sym, _width)
#define PBL_DISPLAY_GC9A01_TX_BUF_INIT(sym)
#endif
/** @endcond */

/**
 * @brief Define a GalaxyCore GC9A01 display.
 *
 * @param sym Symbol of the display.
 * @param _name Name.
 * @param _bus SPI bus.
 * @param _cs Chip select number.
 * @param _max_hz Maximum SPI clock frequency, in Hz.
 * @param _mode SPI mode flags, @c PBL_SPI_*.
 * @param _dc Data/Command GPIO, from PBL_GPIO().
 * @param _reset Reset GPIO, from PBL_GPIO().
 * @param _rotation Panel mounting rotation in degrees (0, 90, 180 or 270).
 * @param _width Panel width, in pixels.
 * @param _height Panel height, in pixels.
 * @param _x_offset Horizontal GRAM offset, in pixels.
 * @param _y_offset Vertical GRAM offset, in pixels.
 * @param ... For a round panel, the pixels hidden at each end of every row of its top half.
 */
#define PBL_DISPLAY_GC9A01_DEFINE(sym, _name, _bus, _cs, _max_hz, _mode, _dc, _reset, _rotation,   \
                                  _width, _height, _x_offset, _y_offset, ...)                      \
  static_assert((_rotation) == 0 || (_rotation) == 90 || (_rotation) == 180 || (_rotation) == 270, \
                "rotation must be 0, 90, 180 or 270 degrees");                                     \
  static_assert((_width) > 0 && (_height) > 0, "panel width and height must be non-zero");         \
  static_assert((_x_offset) + (_width) <= PBL_DISPLAY_GC9A01_MAX_WIDTH,                            \
                "panel exceeds GC9A01 column range");                                              \
  static_assert((_y_offset) + (_height) <= PBL_DISPLAY_GC9A01_MAX_HEIGHT,                          \
                "panel exceeds GC9A01 row range");                                                 \
  __VA_OPT__(static const uint8_t sym##_round_mask[] = {__VA_ARGS__};                              \
             static_assert(PBL_ARRAY_SIZE(sym##_round_mask) == (_height) / 2,                      \
                           "one round mask entry per row of the top half");)                       \
  PBL_DISPLAY_GC9A01_TX_BUF_DEFINE(sym, _width);                                                   \
  PBL_DISPLAY_STATE_DEFINE(sym);                                                                   \
  static struct pbl_display_gc9a01_state sym##_gc9a01_state;                                       \
  PBL_DEVICE_INSTANCE(sym, struct pbl_display_gc9a01, struct pbl_display, disp) {                  \
    .disp = PBL_DISPLAY_INIT(                                                                      \
        sym, _name, nullptr, &pbl_display_gc9a01_ops, _width, _height, PBL_DISPLAY_GC9A01_FORMAT,  \
        ((_rotation) == 180 || (_rotation) == 270) __VA_OPT__(, .round_mask = sym##_round_mask)),  \
    PBL_DISPLAY_GC9A01_TX_BUF_INIT(sym).state = &sym##_gc9a01_state,                               \
    .spi = PBL_SPI_DEV(_bus, _cs, _max_hz, _mode), .dc = _dc, .reset = _reset,                     \
    .mount_rotation = (_rotation), .x_offset = (_x_offset), .y_offset = (_y_offset),               \
  }

/** @} */
