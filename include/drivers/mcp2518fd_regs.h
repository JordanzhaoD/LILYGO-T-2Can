#pragma once
#include <stdint.h>

// MCP2518FD pure-logic constants (no ESP-IDF, no SPI): the pieces of the
// driver that can be pinned byte-for-byte by native tests.
//
// Evidence trail (2026-11-26, Task 1 Step 0):
// - Instruction values (RESET 0x00 / READ 0x03 / WRITE 0x02) are the ones
//   from Longan_CANFD's mcp2518fd_can_dfs.h — the library LILYGO ships with
//   its official t-2can examples, which run on this exact T-2CAN-FD board.
// - SPI header bit layout is pinned by LILYGO's shipped can.ino (lines
//   67-70): READ of address 0x001 puts bytes 0x30 0x01 on the wire, i.e.
//   byte0 = (instruction << 4) | (addr >> 8), byte1 = addr & 0xFF.
//   (The plan draft guessed READ=0x01 -> 0x10; the working example says
//   READ=0x03 -> 0x30. The empirical value wins, per plan Step 0.)
// - Bit timing is computed for this board's 40 MHz crystal (schematic X1
//   "40MHZ +-10ppm" on the MCP2518FD page) targeting classic 500 kbps.

constexpr uint8_t MCP2518_INSTRUCTION_RESET = 0x00;
constexpr uint8_t MCP2518_INSTRUCTION_READ  = 0x03;
constexpr uint8_t MCP2518_INSTRUCTION_WRITE = 0x02;

// The bit timing below is computed for the board's 40 MHz crystal. If an env
// ever declares a different crystal, refuse to build rather than put silent
// wrong bit timing on the bus.
#if defined(MCP2518_CRYSTAL_HZ) && MCP2518_CRYSTAL_HZ != 40000000
#error "mcp2518fd_regs.h pins 500 kbps timing for a 40 MHz crystal; MCP2518_CRYSTAL_HZ disagrees"
#endif

// Operation mode "Classic CAN" (C1CON REQOP field): FD frames disabled,
// classic 8-byte frames only — what the Legacy vehicle bus speaks.
constexpr uint8_t MCP2518_OPMODE_CLASSIC = 0x06;

// Two-byte SPI instruction header for `ins` at 12-bit register/RAM `addr`.
// Encoded as (byte0 << 8) | byte1 for easy byte extraction in tests.
constexpr uint16_t mcp2518_spi_header(uint8_t ins, uint16_t addr)
{
    return static_cast<uint16_t>(
        ((static_cast<uint16_t>(ins & 0x0F)) << 12) | (addr & 0x0FFFu));
}

// C1NBTCFG for 500 kbps @ 40 MHz, 10 Tq per bit, sample point 80%:
//   BRP    [31:24] = 3  (write value; Tq = (BRP+1)/40MHz = 100 ns)
//   NTSEG1 [23:16] = 6  (write value; 6+1 = 7 Tq: prop + phase1)
//   NTSEG2 [15:8]  = 1  (write value; 1+1 = 2 Tq: phase2)
//   NSJW   [7:0]   = 0  (write value; 0+1 = 1 Tq sync jump width)
// 1 sync + 7 seg1 + 2 seg2 = 10 Tq = 1 us = 500 kbps; sample point
// (1+7)/10 = 80%.
constexpr uint32_t mcp2518_nbtcfg_500k_40m()
{
    return 0x03060100u;
}

// C1DBTCFG for classic mode: the data-phase bit timing mirrors the nominal
// phase (same 10 Tq / 80% geometry) so classic frames keep identical timing
// whichever phase the controller samples with.
constexpr uint32_t mcp2518_dbtcfg_500k_40m()
{
    return 0x03060100u;
}
