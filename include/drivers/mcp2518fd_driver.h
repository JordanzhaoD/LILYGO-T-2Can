#pragma once

#ifdef ESP_PLATFORM
#include "drivers/espidf_mcp2518fd.h"
#else
#include <mcp2518fd.h> // native tests provide a virtual chip
#endif

#include <cstring>
#include "../can_frame_types.h"
#include "can_driver.h"
#include "drivers/mcp2518fd_core.h"

// CanDriver wrapper for the MCP2518FD secondary bus, mirroring
// ESP32_MCP2515Driver's semantics exactly: 500 kbps classic init, software
// filtering (the chip receives everything; the filter set is applied on
// read), 5 consecutive TX failures -> recovery with a 3 s cooldown, bus-off
// check throttled to once per second. The chip never carries hardware
// filters: "receive all" is its natural state and setFilters() only stores
// the ID set the software filter lets through.
class ESP32_MCP2518FDDriver : public CanDriver
{
public:
    static constexpr bool kSupportsISR = false;

    explicit ESP32_MCP2518FDDriver(uint8_t csPin) : mcp_(csPin) {}

    bool init() override
    {
        if (!mcp_.begin())
            return false;
        receiveAllMode_ = false;
        consecutiveTxFailures_ = 0;
        return true;
    }

    void setFilters(const uint32_t *ids, uint8_t count) override
    {
        filterCount_ = count > kMaxFilters ? kMaxFilters : count;
        for (uint8_t i = 0; i < filterCount_; i++)
            filterIds_[i] = ids[i];
        receiveAllMode_ = false;
    }

    bool enableInterrupt(void (*)(void)) override
    {
        return false;
    }

    bool read(CanFrame &frame) override
    {
        checkBusOff();
        for (uint8_t drained = 0; drained < kMaxDrainPerRead; drained++)
        {
            uint32_t id = 0;
            uint8_t dlc = 0;
            uint8_t data[8] = {};
            if (!mcp_.readFrame(id, dlc, data))
                return false;
            if (filterCount_ == 0 || matches(id))
            {
                frame.id = id;
                frame.dlc = dlc;
                memcpy(frame.data, data, 8);
                return true;
            }
        }
        return false;
    }

    bool send(const CanFrame &frame) override
    {
        bool ok = mcp_.sendFrame(frame.id & 0x7FF, frame.dlc, frame.data);
        if (ok)
            consecutiveTxFailures_ = 0;
        else
        {
            if (consecutiveTxFailures_ < 0xFF)
                consecutiveTxFailures_++;
            if (consecutiveTxFailures_ >= kMaxConsecutiveTxFailures)
                tryRecover();
        }
        if (onSendFrame)
            onSendFrame(frame, ok);
        return ok;
    }

    // The secondary bus is a recorder/diagnostic bus by default. Receive-all
    // is the chip's natural state; this only widens the software filter.
    void setReceiveAllMode()
    {
        receiveAllMode_ = true;
        filterCount_ = 0;
    }

    uint32_t recoveryCount() const { return recoveryCount_; }
    uint8_t consecutiveTxFailures() const { return consecutiveTxFailures_; }
    uint32_t rxOverrunCount() const { return mcp_.rxOverrunCount(); }

    MCP2518FD &mcp() { return mcp_; }

private:
    static constexpr uint8_t kMaxConsecutiveTxFailures = 5;
    static constexpr uint32_t kRecoveryCooldownMs = 3000;
    static constexpr uint8_t kMaxFilters = 6;
    static constexpr uint8_t kMaxDrainPerRead = 8;

    MCP2518FD mcp_;
    uint32_t filterIds_[kMaxFilters] = {};
    uint8_t filterCount_ = 0;
    bool receiveAllMode_ = false;
    uint8_t consecutiveTxFailures_ = 0;
    uint32_t recoveryCount_ = 0;
    uint32_t lastErrorCheckMs_ = 0;
    uint32_t lastRecoveryMs_ = 0 - kRecoveryCooldownMs;

    bool matches(uint32_t id) const
    {
        for (uint8_t i = 0; i < filterCount_; i++)
            if (filterIds_[i] == id)
                return true;
        return false;
    }

    void checkBusOff()
    {
        uint32_t now = millis();
        if (now - lastErrorCheckMs_ < 1000)
            return;
        lastErrorCheckMs_ = now;
        if (mcp_.readTrec() & MCP2518_TREC_TXBO)
            tryRecover();
    }

    void tryRecover()
    {
        uint32_t now = millis();
        if (now - lastRecoveryMs_ < kRecoveryCooldownMs)
            return;
        lastRecoveryMs_ = now;
        if (!mcp_.begin())
            return;
        consecutiveTxFailures_ = 0;
        recoveryCount_++;
    }
};
