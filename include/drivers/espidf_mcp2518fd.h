#pragma once

#include <cstdint>
#include <cstddef>
#include <driver/gpio.h>
#include <driver/spi_master.h>
#include "platform/espidf_runtime.h"

#include "drivers/mcp2518fd_core.h"

// ESP-IDF SPI transport for the MCP2518FD (T-2CAN-FD V1.0: CS=10, SCK=12,
// MOSI=11, MISO=13 — same pins the classic board used for the MCP2515).
// The protocol logic lives in mcp2518fd_core.h; this class only wires it to
// the ESP SPI master, mirroring espidf_mcp2515.h.
class MCP2518FD : public MCP2518FDCore
{
public:
    explicit MCP2518FD(uint8_t csPin) : MCP2518FDCore(csPin) {}

protected:
    bool exchange(uint8_t *buf, size_t len) override
    {
        ensureBus();
        if (!device_)
            return false;
        spi_transaction_t t = {};
        t.length = len * 8;
        t.tx_buffer = buf;
        t.rx_buffer = buf; // full-duplex, in place
        return spi_device_transmit(device_, &t) == ESP_OK;
    }

    uint32_t millisMs() override { return millis(); }
    void delayMs(uint32_t ms) override { delay(ms); }

private:
    void ensureBus()
    {
        if (device_)
            return;
        spi_bus_config_t bus = {};
        bus.mosi_io_num = SPI_MOSI;
        bus.miso_io_num = SPI_MISO;
        bus.sclk_io_num = SPI_SCK;
        bus.quadwp_io_num = -1;
        bus.quadhd_io_num = -1;
        if (spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO) != ESP_OK &&
            spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO) != ESP_ERR_INVALID_STATE)
            return; // bus init failed: exchange() reports false via device_ check
        spi_device_interface_config_t dev = {};
        dev.clock_speed_hz = 10000000; // 10 MHz: the MCP2518FD's SPI ceiling
        dev.mode = 0;
        dev.spics_io_num = csPin_;
        dev.queue_size = 1;
        if (spi_bus_add_device(SPI2_HOST, &dev, &device_) != ESP_OK)
            device_ = nullptr;
    }

    spi_device_handle_t device_ = nullptr;
};
