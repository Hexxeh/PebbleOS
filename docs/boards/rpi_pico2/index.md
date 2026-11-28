# Raspberry Pi Pico 2 (rpi_pico2)

## Overview

:::{div} board-card

:Board: `rpi_pico2`
:SoC: Raspberry Pi RP2350A
:::

The Raspberry Pi Pico 2 is the development board for the Raspberry Pi RP2350A.
PebbleOS runs on Cortex-M33 Core 0, as secure code.

## Hardware

- **SoC**: Raspberry Pi RP2350A, with dual Arm Cortex-M33 cores with FPU at
  150 MHz and 520 KiB SRAM
- **Flash**: 4 MiB external QSPI NOR flash, mapped for execute-in-place
- **Clocks**: 12 MHz crystal oscillator (`XOSC`), feeding `PLL_SYS` at 150 MHz
  and `PLL_USB` at 48 MHz
- **Buttons**: four active-low user buttons wired to GPIO2 (`Up`), GPIO3
  (`Select`), GPIO4 (`Down`), and GPIO5 (`Back`)
- **Display**: 240x240 round GC9A01 SPI TFT on `spi1` (GPIO8 `DC`, GPIO9 `CS`,
  GPIO10 `SCK`, GPIO11 `MOSI`, GPIO12 `RST`)
- **Console**: PL011 UART0 on GPIO0 (TX) and GPIO1 (RX) at 1000000 baud
- **Debug**: 3-pin SWD header compatible with the Raspberry Pi Debug Probe
  (CMSIS-DAP)

## Flashing

Connect a CMSIS-DAP probe (such as the Raspberry Pi Debug Probe) to the SWD
header and flash with the `openocd` runner.
