/* SPDX-FileCopyrightText: 2026 Core Devices LLC */
/* SPDX-License-Identifier: Apache-2.0 */

#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <pbl/devicetree.h>
#include <pbl/drivers/flash/rp2350.h>
#include <pbl/kernel/compiler.h>
#include <pbl/util/math.h>
#include <pbl/util/misc.h>
#include <pbl/util/size.h>

#define RP2350_BOOTRAM_BASE          0x400E0000U
#define RP2350_BOOT2_SIZE_WORDS      64U
#define RP2350_BLOCK_ERASE_CMD       0xD8U
#define RP2350_ERASED_BYTE           0xFFU
#define BOOTROM_TABLE_LOOKUP_OFFSET  0x00000016U
#define BOOTROM_RT_FLAG_FUNC_ARM_SEC 0x0004U
#define BOOTROM_CODE(c1, c2)         ((uint32_t)(c1) | ((uint32_t)(c2) << 8))

typedef void *(*rom_table_lookup_fn)(uint32_t code, uint32_t mask);
typedef void (*rom_connect_internal_flash_fn)(void);
typedef void (*rom_flash_exit_xip_fn)(void);
typedef void (*rom_flash_range_erase_fn)(uint32_t addr, size_t count, uint32_t block_size,
                                         uint8_t block_cmd);
typedef void (*rom_flash_range_program_fn)(uint32_t addr, const uint8_t *data, size_t count);
typedef void (*rom_flash_flush_cache_fn)(void);
typedef void (*xip_setup_fn)(void);

static rom_connect_internal_flash_fn s_connect_internal_flash;
static rom_flash_exit_xip_fn s_flash_exit_xip;
static rom_flash_range_erase_fn s_flash_range_erase;
static rom_flash_range_program_fn s_flash_range_program;
static rom_flash_flush_cache_fn s_flash_flush_cache;

// Saved XIP setup stub copied from BOOTRAM so XIP can be restored from SRAM.
static uint32_t s_xip_setup[RP2350_BOOT2_SIZE_WORDS];
static uint8_t s_page_buf[PAGE_SIZE_BYTES];

static const struct pbl_flash_rp2350 *prv_rp2350(const struct pbl_flash *flash) {
  return PBL_CONTAINER_OF(flash, const struct pbl_flash_rp2350, flash);
}

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Warray-bounds"
static void *prv_rom_func(uint32_t code) {
  rom_table_lookup_fn lookup =
      (rom_table_lookup_fn)(uintptr_t)(*(const volatile uint16_t *)BOOTROM_TABLE_LOOKUP_OFFSET);

  return lookup(code, BOOTROM_RT_FLAG_FUNC_ARM_SEC);
}
#pragma GCC diagnostic pop

static PBL_ALWAYS_INLINE uint32_t prv_irq_save(void) {
  uint32_t primask;

  __asm__ volatile("mrs %0, primask\n\tcpsid i" : "=r"(primask) : : "memory");
  return primask;
}

static PBL_ALWAYS_INLINE void prv_irq_restore(uint32_t primask) {
  __asm__ volatile("msr primask, %0" : : "r"(primask) : "memory");
}

static int prv_init(const struct pbl_flash *flash) {
  const volatile uint32_t *bootram = (const volatile uint32_t *)RP2350_BOOTRAM_BASE;

  (void)flash;

  s_connect_internal_flash = (rom_connect_internal_flash_fn)prv_rom_func(BOOTROM_CODE('I', 'F'));
  s_flash_exit_xip = (rom_flash_exit_xip_fn)prv_rom_func(BOOTROM_CODE('E', 'X'));
  s_flash_range_erase = (rom_flash_range_erase_fn)prv_rom_func(BOOTROM_CODE('R', 'E'));
  s_flash_range_program = (rom_flash_range_program_fn)prv_rom_func(BOOTROM_CODE('R', 'P'));
  s_flash_flush_cache = (rom_flash_flush_cache_fn)prv_rom_func(BOOTROM_CODE('F', 'C'));

  if (s_connect_internal_flash == nullptr || s_flash_exit_xip == nullptr ||
      s_flash_range_erase == nullptr || s_flash_range_program == nullptr ||
      s_flash_flush_cache == nullptr) {
    return -ENODEV;
  }

  for (size_t i = 0U; i < PBL_ARRAY_SIZE(s_xip_setup); i++) {
    s_xip_setup[i] = bootram[i];
  }

  return 0;
}

static int prv_read(const struct pbl_flash *flash, uint32_t addr, void *buf, size_t len) {
  memcpy(buf, (const void *)(prv_rp2350(flash)->mem + addr), len);
  return 0;
}

static void prv_xip_program_page(uint32_t page_addr) {
  xip_setup_fn restore_xip = (xip_setup_fn)((uintptr_t)s_xip_setup | 1U);
  uint32_t key = prv_irq_save();

  __asm__ volatile("dsb sy" : : : "memory");
  s_connect_internal_flash();
  s_flash_exit_xip();
  s_flash_range_program(page_addr, s_page_buf, sizeof(s_page_buf));
  s_flash_flush_cache();
  restore_xip();
  __asm__ volatile("isb" : : : "memory");

  prv_irq_restore(key);
}

static void prv_xip_erase_range(uint32_t addr, uint32_t size, uint32_t block_size) {
  xip_setup_fn restore_xip = (xip_setup_fn)((uintptr_t)s_xip_setup | 1U);
  uint32_t key = prv_irq_save();

  __asm__ volatile("dsb sy" : : : "memory");
  s_connect_internal_flash();
  s_flash_exit_xip();
  s_flash_range_erase(addr, size, block_size, RP2350_BLOCK_ERASE_CMD);
  s_flash_flush_cache();
  restore_xip();
  __asm__ volatile("isb" : : : "memory");

  prv_irq_restore(key);
}

static int prv_write(const struct pbl_flash *flash, uint32_t addr, const void *buf, size_t len) {
  const uint8_t *src = buf;

  (void)flash;

  while (len > 0U) {
    uint32_t page_addr = addr & ~(PAGE_SIZE_BYTES - 1U);
    uint32_t page_off = addr & (PAGE_SIZE_BYTES - 1U);
    size_t chunk = PBL_MIN(len, PAGE_SIZE_BYTES - page_off);

    memset(s_page_buf, RP2350_ERASED_BYTE, sizeof(s_page_buf));
    memcpy(s_page_buf + page_off, src, chunk);

    prv_xip_program_page(page_addr);

    addr += chunk;
    src += chunk;
    len -= chunk;
  }

  return 0;
}

static int prv_erase(const struct pbl_flash *flash, uint32_t addr, uint32_t size) {
  const struct pbl_flash_geometry *geo = flash->geometry;

  if (size != geo->subsector_size && size != geo->sector_size) {
    return -EINVAL;
  }

  prv_xip_erase_range(addr, size, geo->sector_size);

  return 1;
}

const struct pbl_flash_ops pbl_flash_rp2350_ops = {
  .init = prv_init,
  .read = prv_read,
  .write = prv_write,
  .erase = prv_erase,
};

#include PBL_DT_INSTANCES(raspberrypi_rp2350_flash)
