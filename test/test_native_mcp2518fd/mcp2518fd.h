#pragma once

#include <cstdint>
#include <cstring>

#include "SPI.h" // native millis()/delay() shims
#include "drivers/mcp2518fd_core.h"

// A virtual MCP2518FD chip for native tests: it implements only the SPI
// transport primitive and emulates the register/RAM map plus the handful of
// SFR semantics the driver protocol depends on (mode transitions after RESET
// and C1CON writes, config-mode-only register bits, TXQ completion on TXREQ,
// RX FIFO delivery via UA + UINC, HS/C event-bit clearing on write-0,
// TREC bus-off bit). Everything above the transport — init sequence, bit
// timing writes, frame packing, FIFO pops — is the REAL shared core logic,
// so the tests pin the protocol the hardware will actually see.
class MCP2518FD : public MCP2518FDCore
{
public:
    static constexpr uint32_t kSfrBytes = 0x400;
    static constexpr uint32_t kRamBase = 0x400;
    static constexpr uint32_t kRamBytes = 0x800;

    explicit MCP2518FD(uint8_t csPin) : MCP2518FDCore(csPin)
    {
        initPorState();
    }

    // ── scripted inputs (what each test arranges) ──
    bool stuckMode = false; // OPMOD never follows REQOP: mode confirm must time out
    bool txFail = false;    // transmissions complete aborted (TXABT)
    bool txEvents = false;  // transmissions complete OK but with TXLARB|TXERR event bits set
    bool txHang = false;    // TXREQ never completes (bus dead): send must time out and abort
    int exchangeCount = 0;

    void setBusOff(bool on)
    {
        uint32_t t = get32(map_ + 0x034);
        t = on ? (t | (1u << 21)) : (t & ~(1u << 21));
        put32(map_ + 0x034, t);
    }

    void setRxOverrun(bool on)
    {
        uint32_t sta = get32(map_ + 0x060);
        sta = on ? (sta | (1u << 3)) : (sta & ~(1u << 3)); // RXOVIF
        put32(map_ + 0x060, sta);
    }

    void scriptRx(uint32_t id, const uint8_t *data, uint8_t dlc)
    {
        uint8_t obj[16] = {};
        put32(obj + 0, id & 0x7FF);      // R0: SID
        put32(obj + 4, dlc & 0x0F);      // R1: classic flags all 0, DLC
        for (uint8_t i = 0; i < 8; i++)
            obj[8 + i] = i < dlc ? data[i] : 0;
        uint32_t ua = get32(map_ + 0x064);
        memcpy(map_ + ua, obj, sizeof(obj));
        hasRx_ = true;
        syncRxFifoSta();
    }

    // ── observable outputs ──
    int resetCount = 0;
    uint32_t reg(uint32_t addr) const { return get32(map_ + addr); }
    uint32_t ramWord(uint32_t addr) const { return get32(map_ + addr); }
    bool rxPending() const { return hasRx_; }
    uint32_t lastSentId = 0;
    uint8_t lastSentDlc = 0;
    uint8_t lastSentData[8] = {};

protected:
    bool exchange(uint8_t *buf, size_t len) override
    {
        exchangeCount++;
        if (len < 2)
            return false;
        uint16_t header = static_cast<uint16_t>((buf[0] << 8) | buf[1]);
        uint8_t ins = header >> 12;
        uint16_t addr = header & 0x0FFF;
        switch (ins)
        {
        case MCP2518_INSTRUCTION_RESET:
            memset(map_, 0, sizeof(map_));
            resetCount++;
            hasRx_ = false;
            put32(map_ + 0x000, 4u << 21); // OPMOD = Configuration (POR state)
            break;
        case MCP2518_INSTRUCTION_READ:
            memcpy(buf + 2, map_ + addr, len - 2);
            break;
        case MCP2518_INSTRUCTION_WRITE:
            applyWrite(addr, buf + 2, len - 2);
            break;
        default:
            return false;
        }
        return true;
    }

    uint32_t millisMs() override { return millis(); }
    void delayMs(uint32_t ms) override { delay(ms); }

private:
    uint8_t map_[kSfrBytes + kRamBytes] = {};
    bool hasRx_ = false;

    // POR state: OPMOD = Configuration mode (REGISTER 3-7, R-100).
    void initPorState()
    {
        put32(map_ + 0x000, 4u << 21);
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

    // Configuration-mode-only fields (REGISTER 3-x, note "can only be
    // modified in Configuration mode"): writes outside Configuration mode
    // leave them untouched. The driver must therefore configure them BEFORE
    // requesting the mode — this enforcement is what pins the init order.
    static constexpr uint32_t kCfgTxqen = 1u << 20;                                    // C1CON.TXQEN
    static constexpr uint32_t kCfgFifo = (7u << 29) | (0x1Fu << 24) | (1u << 0);       // PLSIZE | FSIZE | TXEN

    void applyWrite(uint16_t addr, const uint8_t *data, size_t len)
    {
        const bool inConfig = ((get32(map_ + 0x000) >> 21) & 7) == 4;
        uint32_t mask = 0;   // chip-owned bits: the CPU write cannot change them
        uint32_t held = 0;   // their pre-write values

        if (addr == 0x000)
        {
            mask = (7u << 21) | (inConfig ? 0u : kCfgTxqen); // OPMOD (+TXQEN outside config)
            held = get32(map_ + 0x000) & mask;
        }
        else if (addr == 0x050 || addr == 0x05C)
        {
            if (!inConfig)
            {
                mask = kCfgFifo;
                held = get32(map_ + addr) & mask;
            }
        }

        memcpy(map_ + addr, data, len); // the CPU write lands...

        // ...but chip-owned bits keep their pre-write values.
        if (mask)
        {
            uint32_t v = get32(map_ + addr);
            put32(map_ + addr, (v & ~mask) | held);
        }

        if (addr == 0x000)
        {
            uint32_t con = get32(map_ + 0x000);
            if (!stuckMode)
            {
                uint32_t reqop = (con >> 24) & 7;
                con = (con & ~(7u << 21)) | (reqop << 21);
            }
            put32(map_ + 0x000, con);
        }
        else if (addr == 0x050)
        {
            uint32_t txq = get32(map_ + 0x050);
            if (txq & (1u << 9)) // TXREQ: transmit the staged message now
                completeTx();
            else if (inConfig && (txq & 1u))
                put32(map_ + 0x058, kRamBase); // C1TXQUA allocation
        }
        else if (addr == 0x05C)
        {
            uint32_t fifo = get32(map_ + 0x05C);
            if (inConfig && (fifo & 1u) == 0)
                put32(map_ + 0x064, kRamBase + 16); // C1FIFOUA1 allocation
            if (fifo & (1u << 8)) // UINC: the consumed message was popped
                hasRx_ = false;
            syncRxFifoSta();
        }
        // addr == 0x060 (FIFOSTA1): the memcpy already applied HS/C write-0
        // clearing, which is exactly the chip's documented behavior.
    }

    void completeTx()
    {
        if (txHang)
            return; // bus dead: TXREQ stays set until the driver aborts
        const uint8_t *obj = map_ + get32(map_ + 0x058);
        lastSentId = get32(obj + 0) & 0x7FF;
        lastSentDlc = get32(obj + 4) & 0x0F;
        memcpy(lastSentData, obj + 8, 8);
        uint32_t con = get32(map_ + 0x050);
        con &= ~(1u << 9); // TXREQ clears on completion
        put32(map_ + 0x050, con);
        uint32_t sta = get32(map_ + 0x054);
        if (txFail)
            sta |= (1u << 7); // TXABT: the message was aborted, never sent
        if (txEvents)
            sta |= (1u << 6) | (1u << 5); // TXLARB|TXERR: sent despite events
        put32(map_ + 0x054, sta);
    }

    void syncRxFifoSta()
    {
        uint32_t sta = get32(map_ + 0x060);
        sta = (sta & ~1u) | (hasRx_ ? 1u : 0u);
        put32(map_ + 0x060, sta);
    }
};
