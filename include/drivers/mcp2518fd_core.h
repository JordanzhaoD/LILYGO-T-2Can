#pragma once
#include <cstdint>
#include <cstddef>
#include <cstring>

#include "drivers/mcp2518fd_regs.h"

// MCP2518FD protocol logic, shared by the ESP-IDF transport and the native
// test double. Everything here speaks to the chip through three primitives:
//   exchange(buf, len) — one full-duplex SPI transaction, CS handled by the
//                        subclass; buf[0..2) is the 2-byte instruction header,
//                        for reads buf[2..len) receives the register bytes.
//   millisMs()/delayMs() — the subclass's clock.
//
// Register addresses and bit fields: datasheet Table 3-2 and REGISTER 3-7ff
// (DS20006027B), cross-checked against the Longan_CANFD dfs header that ships
// with LILYGO's official t-2can examples for this exact board:
//   C1CON 0x000, C1NBTCFG 0x004, C1DBTCFG 0x008, C1TREC 0x034,
//   C1TXQCON 0x050, C1TXQSTA 0x054, C1TXQUA 0x058,
//   C1FIFOCON1 0x05C, C1FIFOSTA1 0x060, C1FIFOUA1 0x064, RAM 0x400-0xBFF.
constexpr uint16_t MCP2518_C1CON      = 0x000;
constexpr uint16_t MCP2518_C1NBTCFG   = 0x004;
constexpr uint16_t MCP2518_C1DBTCFG   = 0x008;
constexpr uint16_t MCP2518_C1TREC     = 0x034;
constexpr uint16_t MCP2518_C1TXQCON   = 0x050;
constexpr uint16_t MCP2518_C1TXQSTA   = 0x054;
constexpr uint16_t MCP2518_C1TXQUA    = 0x058;
constexpr uint16_t MCP2518_C1FIFOCON1 = 0x05C;
constexpr uint16_t MCP2518_C1FIFOSTA1 = 0x060;
constexpr uint16_t MCP2518_C1FIFOUA1  = 0x064;

constexpr uint32_t MCP2518_CON_REQOP_MASK = 7u << 24;
constexpr uint32_t MCP2518_CON_OPMOD_MASK = 7u << 21;
constexpr uint32_t MCP2518_CON_TXQEN      = 1u << 20;
constexpr uint32_t MCP2518_FIFO_TXEN      = 1u << 0;
constexpr uint32_t MCP2518_FIFO_UINC      = 1u << 8;
constexpr uint32_t MCP2518_FIFO_TXREQ     = 1u << 9;
constexpr uint32_t MCP2518_STA_TXABT      = 1u << 7;
constexpr uint32_t MCP2518_STA_TXLARB     = 1u << 6;
constexpr uint32_t MCP2518_STA_TXERR      = 1u << 5;
constexpr uint32_t MCP2518_STA_TFNRFNIF   = 1u << 0; // RX FIFO 1: not empty
constexpr uint32_t MCP2518_STA_RXOVIF     = 1u << 3; // RX FIFO 1: overflowed
constexpr uint32_t MCP2518_TREC_TXBO      = 1u << 21;

class MCP2518FDCore
{
public:
    explicit MCP2518FDCore(uint8_t csPin) : csPin_(csPin) {}

    uint8_t csPin() const { return csPin_; }

    // Reset + full classic-mode 500 kbps configuration. Fail-closed: any
    // unconfirmed step returns false and the chip stays unusable until the
    // next begin() succeeds.
    // Order matters: FSIZE/PLSIZE/TXQEN are Configuration-mode-only, so the
    // FIFO/TXQ setup must be written BEFORE the C1CON write that requests
    // the Classic CAN 2.0 mode (REQOP=110) and ends Configuration mode.
    bool begin()
    {
        // Datasheet 4.1.1: RESET should only be issued after the device is
        // in Configuration mode. On POR it already is; after a mid-run
        // recovery it may be in Normal/Bus-off — request the mode first,
        // best-effort (a wedged chip gets the RESET regardless, which is
        // the recovery tool of last resort).
        if ((read32(MCP2518_C1CON) & MCP2518_CON_OPMOD_MASK) != (4u << 21))
        {
            write32(MCP2518_C1CON,
                    (read32(MCP2518_C1CON) & ~MCP2518_CON_REQOP_MASK) | (4u << 24));
            waitForOpmod(4, kModeConfirmTimeoutMs);
        }
        alignas(4) uint8_t buf[2] = {}; // RESET instruction header = 0x0000
        if (!exchange(buf, sizeof(buf)))
            return false;
        delayMs(10);
        if (!waitForOpmod(4, kModeConfirmTimeoutMs)) // OPMOD = Configuration
            return false;
        write32(MCP2518_C1NBTCFG, mcp2518_nbtcfg_500k_40m());
        write32(MCP2518_C1DBTCFG, mcp2518_dbtcfg_500k_40m());
        // TXQ: FSIZE=0 (1 message), PLSIZE=0 (8-byte payload), TXEN.
        write32(MCP2518_C1TXQCON, MCP2518_FIFO_TXEN);
        // RX FIFO 1: TXEN=0 (receive), 16 messages (FSIZE write value 15),
        // 8-byte payload (PLSIZE=0), no IRQs. Depth matters: the CAN task
        // may spend ~1-2 ms in the TWAI pipeline before draining this FIFO;
        // at vehicle bus rates 1-deep overflowed silently.
        write32(MCP2518_C1FIFOCON1, (kRxFifoDepth - 1) << 24);
        // Request Classic CAN 2.0 mode and enable the TXQ RAM window.
        write32(MCP2518_C1CON,
                (static_cast<uint32_t>(MCP2518_OPMODE_CLASSIC) << 24) | MCP2518_CON_TXQEN);
        if (!waitForOpmod(MCP2518_OPMODE_CLASSIC, kModeConfirmTimeoutMs))
            return false;
        return true;
    }

    // Pop one classic frame from RX FIFO 1 (receive-all: no chip filters are
    // configured; the wrapper applies the software filter). Returns false
    // when the FIFO is empty. The 16-byte receive object without a time
    // stamp (RXTSEN=0): R0=id, R1=flags+DLC, R2/R3=data.
    bool readFrame(uint32_t &id, uint8_t &dlc, uint8_t data[8])
    {
        // FIFOSTA1 (0x060) and FIFOUA1 (0x064) are adjacent: one 8-byte read.
        alignas(4) uint8_t hdr[8] = {};
        if (!readBytes(MCP2518_C1FIFOSTA1, hdr, sizeof(hdr)))
            return false;
        const uint32_t sta = get32(hdr);
        const uint32_t ua = get32(hdr + 4);
        if (sta & MCP2518_STA_RXOVIF)
        {
            // Overflow diagnostic: the chip dropped messages it could not
            // store. Count it and clear the flag (HS/C: cleared by writing 0).
            rxOverruns_++;
            write32(MCP2518_C1FIFOSTA1, sta & ~MCP2518_STA_RXOVIF);
        }
        if ((sta & MCP2518_STA_TFNRFNIF) == 0)
            return false;
        alignas(4) uint8_t obj[16] = {};
        if (!readBytes(static_cast<uint16_t>(ua), obj, sizeof(obj)))
            return false;
        id = get32(obj) & 0x7FF; // base format SID (this bus is 11-bit only)
        dlc = get32(obj + 4) & 0x0F;
        if (dlc > 8)
            dlc = 8;
        memcpy(data, obj + 8, 8);
        // Hand the slot back: set UINC so the FIFO tail advances. (In Normal
        // mode the config-only fields of FIFOCON1 are read-only, so writing
        // the whole word is safe; this skips the extra read of an RMW.)
        write32(MCP2518_C1FIFOCON1, MCP2518_FIFO_UINC | ((kRxFifoDepth - 1) << 24));
        return true;
    }

    // Messages the chip reported dropped (RX FIFO overflow).
    uint32_t rxOverrunCount() const { return rxOverruns_; }

    // Stage a classic frame into the TXQ window and request transmission.
    // Fails on TXABT/TXLARB/TXERR reported by the status register.
    bool sendFrame(uint32_t id, uint8_t dlc, const uint8_t data[8])
    {
        if (dlc > 8)
            return false;
        uint32_t ua = read32(MCP2518_C1TXQUA);
        alignas(4) uint8_t obj[16] = {};
        put32(obj, id & 0x7FF);
        put32(obj + 4, dlc & 0x0F); // classic: FDF/BRS/RTR/IDE/ESI all 0
        for (uint8_t i = 0; i < 8; i++)
            obj[8 + i] = i < dlc ? data[i] : 0;
        if (!writeBytes(static_cast<uint16_t>(ua), obj, sizeof(obj)))
            return false;
        write32(MCP2518_C1TXQCON,
                read32(MCP2518_C1TXQCON) | MCP2518_FIFO_TXREQ | MCP2518_FIFO_UINC);
        // Poll TXREQ: a tight burst of SPI reads first (~25 us each, a healthy
        // ACK clears within a few), then a 1 ms cadence until the deadline.
        // Every successful send must cost the CAN task microseconds, not the
        // millisecond-plus a blind delay would cost (the wheel engines burst
        // 3 frames per reminder).
        uint32_t deadline = millisMs() + kTxCompleteTimeoutMs;
        bool done = false;
        for (int tight = 0;; tight++)
        {
            if ((read32(MCP2518_C1TXQCON) & MCP2518_FIFO_TXREQ) == 0)
            {
                done = true;
                break;
            }
            if (tight < kTxTightPolls)
                continue;
            if (millisMs() >= deadline)
                break;
            delayMs(1);
        }
        if (!done)
        {
            // Bus dead (no ACK): abort the request so the stale slot cannot
            // be silently overwritten by the next send.
            write32(MCP2518_C1TXQCON, read32(MCP2518_C1TXQCON) & ~MCP2518_FIFO_TXREQ);
            return false;
        }
        // TXABT = the message never went out. TXLARB/TXERR are per-message
        // event bits (REGISTER 3-30 note 2/3): they survive a successful
        // retransmission, so they must NOT fail the send — losing
        // arbitration on a shared bus and winning on retry is normal.
        uint32_t sta = read32(MCP2518_C1TXQSTA);
        return (sta & MCP2518_STA_TXABT) == 0;
    }

    // Transmit error counters / bus-off flag register.
    uint32_t readTrec() { return read32(MCP2518_C1TREC); }

protected:
    virtual bool exchange(uint8_t *buf, size_t len) = 0;
    virtual uint32_t millisMs() = 0;
    virtual void delayMs(uint32_t ms) = 0;

    uint8_t csPin_;
    uint32_t rxOverruns_ = 0;

    static constexpr uint32_t kModeConfirmTimeoutMs = 50;
    static constexpr uint32_t kTxCompleteTimeoutMs = 25;
    static constexpr int kTxTightPolls = 32; // ~0.8 ms of immediate SPI reads
    static constexpr uint32_t kRxFifoDepth = 16;

    bool waitForOpmod(uint32_t mode, uint32_t timeoutMs)
    {
        uint32_t deadline = millisMs() + timeoutMs;
        for (;;)
        {
            if ((read32(MCP2518_C1CON) & MCP2518_CON_OPMOD_MASK) == (mode << 21))
                return true;
            if (millisMs() >= deadline)
                return false;
            delayMs(1);
        }
    }

    uint32_t read32(uint16_t addr)
    {
        alignas(4) uint8_t buf[6] = {};
        put16(buf, mcp2518_spi_header(MCP2518_INSTRUCTION_READ, addr));
        if (!exchange(buf, sizeof(buf)))
            return 0;
        return get32(buf + 2);
    }

    void write32(uint16_t addr, uint32_t value)
    {
        alignas(4) uint8_t buf[6] = {};
        put16(buf, mcp2518_spi_header(MCP2518_INSTRUCTION_WRITE, addr));
        put32(buf + 2, value);
        exchange(buf, sizeof(buf));
    }

    bool readBytes(uint16_t addr, uint8_t *out, size_t len)
    {
        if (2 + len > 18)
            return false;
        alignas(4) uint8_t buf[18] = {};
        put16(buf, mcp2518_spi_header(MCP2518_INSTRUCTION_READ, addr));
        if (!exchange(buf, 2 + len))
            return false;
        memcpy(out, buf + 2, len);
        return true;
    }

    bool writeBytes(uint16_t addr, const uint8_t *in, size_t len)
    {
        if (2 + len > 18)
            return false;
        alignas(4) uint8_t buf[18] = {};
        put16(buf, mcp2518_spi_header(MCP2518_INSTRUCTION_WRITE, addr));
        memcpy(buf + 2, in, len);
        return exchange(buf, 2 + len);
    }

    static uint16_t get16(const uint8_t *p)
    {
        return static_cast<uint16_t>((p[0] << 8) | p[1]);
    }

    static void put16(uint8_t *p, uint16_t v)
    {
        p[0] = (v >> 8) & 0xFF;
        p[1] = v & 0xFF;
    }

    static uint32_t get32(const uint8_t *p)
    {
        return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
               (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
    }

    static void put32(uint8_t *p, uint32_t v)
    {
        p[0] = v & 0xFF;
        p[1] = (v >> 8) & 0xFF;
        p[2] = (v >> 16) & 0xFF;
        p[3] = (v >> 24) & 0xFF;
    }
};
