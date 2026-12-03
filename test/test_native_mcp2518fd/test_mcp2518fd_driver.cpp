#include <unity.h>

#include "drivers/mcp2518fd_driver.h"

uint32_t fakeMillis = 0;
uint32_t fakeDelayMs = 0;

static ESP32_MCP2518FDDriver *drv = nullptr;

void setUp()
{
    fakeMillis = 0;
    fakeDelayMs = 0;
    delete drv;
    drv = new ESP32_MCP2518FDDriver(10);
}

void tearDown()
{
    delete drv;
    drv = nullptr;
}

static const uint8_t kFrameData[8] = {0xDE, 0xAD, 0xBE, 0xEF, 0x01, 0x02, 0x03, 0x04};

// ── Pin 1: init sequence ──

void test_init_writes_500k_40m_bit_timing_registers()
{
    TEST_ASSERT_TRUE(drv->init());
    TEST_ASSERT_EQUAL_HEX32(0x03060100, drv->mcp().reg(0x004)); // C1NBTCFG
    TEST_ASSERT_EQUAL_HEX32(0x03060100, drv->mcp().reg(0x008)); // C1DBTCFG
}

void test_init_requests_classic_mode_with_txq_enabled()
{
    TEST_ASSERT_TRUE(drv->init());
    uint32_t con = drv->mcp().reg(0x000);
    TEST_ASSERT_EQUAL_UINT32(6, (con >> 24) & 7);            // REQOP = classic
    TEST_ASSERT_EQUAL_UINT32(6, (con >> 21) & 7);            // OPMOD confirmed = classic
    TEST_ASSERT_EQUAL_UINT32(1, (con >> 20) & 1);            // TXQEN
    TEST_ASSERT_EQUAL_UINT32(1, drv->mcp().reg(0x050) & 1);  // C1TXQCON.TXEN
    TEST_ASSERT_EQUAL_UINT32(0, drv->mcp().reg(0x05C) & 1);  // FIFOCON1 is a receive FIFO
}

void test_init_fails_closed_when_mode_never_confirms()
{
    drv->mcp().stuckMode = true;
    TEST_ASSERT_FALSE(drv->init());
    TEST_ASSERT_EQUAL_UINT32(4, (drv->mcp().reg(0x000) >> 21) & 7); // still config mode
}

void test_init_resets_the_chip_once()
{
    TEST_ASSERT_TRUE(drv->init());
    TEST_ASSERT_EQUAL_INT(1, drv->mcp().resetCount);
}

// ── Pin 2: 5 consecutive TX failures trigger one rate-limited recovery ──

void test_five_consecutive_send_failures_trigger_one_recovery()
{
    TEST_ASSERT_TRUE(drv->init());
    int resetsAfterInit = drv->mcp().resetCount;
    drv->mcp().txFail = true;
    CanFrame f;
    f.id = 0x045;
    for (int i = 0; i < 5; i++)
        TEST_ASSERT_FALSE(drv->send(f));
    TEST_ASSERT_EQUAL_UINT32(1, drv->recoveryCount());
    TEST_ASSERT_TRUE(drv->mcp().resetCount > resetsAfterInit);
    TEST_ASSERT_EQUAL_UINT8(0, drv->consecutiveTxFailures());
}

void test_recovery_cooldown_boundary_is_exact()
{
    TEST_ASSERT_TRUE(drv->init());
    drv->mcp().txFail = true;
    CanFrame f;
    f.id = 0x045;
    uint32_t tStart = fakeMillis; // failing sends cost no simulated time
    for (int i = 0; i < 5; i++)
        drv->send(f); // recovery #1 starts at tStart == lastRecoveryMs_
    TEST_ASSERT_EQUAL_UINT32(1, drv->recoveryCount());
    fakeMillis = tStart + 2999; // 1 ms inside the 3 s cooldown
    for (int i = 0; i < 5; i++)
        drv->send(f);
    TEST_ASSERT_EQUAL_UINT32(1, drv->recoveryCount());
    fakeMillis = tStart + 3000; // exactly at the boundary
    drv->send(f);
    TEST_ASSERT_EQUAL_UINT32(2, drv->recoveryCount());
}

void test_send_success_resets_the_failure_counter()
{
    TEST_ASSERT_TRUE(drv->init());
    CanFrame f;
    f.id = 0x045;
    f.dlc = 8;
    memcpy(f.data, kFrameData, 8);
    TEST_ASSERT_TRUE(drv->send(f));
    TEST_ASSERT_EQUAL_UINT8(0, drv->consecutiveTxFailures());
}

// ── Pin 3: read decodes frames from the chip's RAM ──

void test_read_without_a_frame_returns_false()
{
    TEST_ASSERT_TRUE(drv->init());
    CanFrame f;
    TEST_ASSERT_FALSE(drv->read(f));
}

void test_read_returns_the_scripted_frame_intact()
{
    TEST_ASSERT_TRUE(drv->init());
    drv->mcp().scriptRx(0x399, kFrameData, 8);
    CanFrame f;
    TEST_ASSERT_TRUE(drv->read(f));
    TEST_ASSERT_EQUAL_UINT32(0x399, f.id);
    TEST_ASSERT_EQUAL_UINT8(8, f.dlc);
    TEST_ASSERT_EQUAL_HEX8(0xDE, f.data[0]);
    TEST_ASSERT_EQUAL_HEX8(0xAD, f.data[1]);
    TEST_ASSERT_EQUAL_HEX8(0xEF, f.data[3]);
    TEST_ASSERT_EQUAL_HEX8(0x04, f.data[7]);
}

void test_read_consumes_the_frame()
{
    TEST_ASSERT_TRUE(drv->init());
    drv->mcp().scriptRx(0x399, kFrameData, 8);
    CanFrame f;
    TEST_ASSERT_TRUE(drv->read(f));
    TEST_ASSERT_FALSE(drv->mcp().rxPending());
    TEST_ASSERT_FALSE(drv->read(f)); // FIFO is now empty
}

// ── Pin 4: software filtering mirrors the 2515 hardware filter semantics ──

void test_filters_pass_only_matching_ids()
{
    TEST_ASSERT_TRUE(drv->init());
    uint32_t ids[1] = {0x399};
    drv->setFilters(ids, 1);
    drv->mcp().scriptRx(0x045, kFrameData, 8);
    CanFrame f;
    TEST_ASSERT_FALSE(drv->read(f)); // non-matching frame swallowed, not surfaced
    drv->mcp().scriptRx(0x399, kFrameData, 8);
    TEST_ASSERT_TRUE(drv->read(f));
    TEST_ASSERT_EQUAL_UINT32(0x399, f.id);
}

void test_no_filters_receive_everything()
{
    TEST_ASSERT_TRUE(drv->init());
    drv->mcp().scriptRx(0x123, kFrameData, 4);
    CanFrame f;
    TEST_ASSERT_TRUE(drv->read(f));
    TEST_ASSERT_EQUAL_UINT8(4, f.dlc);
}

void test_receive_all_mode_clears_the_filters()
{
    TEST_ASSERT_TRUE(drv->init());
    uint32_t ids[1] = {0x399};
    drv->setFilters(ids, 1);
    drv->setReceiveAllMode();
    drv->mcp().scriptRx(0x123, kFrameData, 8);
    CanFrame f;
    TEST_ASSERT_TRUE(drv->read(f));
    TEST_ASSERT_EQUAL_UINT32(0x123, f.id);
}

// ── Pin 7: send packs a classic object into chip RAM (byte order pinned) ──

void test_send_writes_the_classic_object_into_chip_ram()
{
    TEST_ASSERT_TRUE(drv->init());
    CanFrame f;
    f.id = 0x2BF;
    f.dlc = 8;
    memcpy(f.data, kFrameData, 8);
    TEST_ASSERT_TRUE(drv->send(f));
    TEST_ASSERT_EQUAL_UINT32(0x2BF, drv->mcp().ramWord(0x400));      // T0: SID
    TEST_ASSERT_EQUAL_UINT32(8, drv->mcp().ramWord(0x404));          // T1: flags 0 + DLC
    TEST_ASSERT_EQUAL_UINT32(0xEFBEADDE, drv->mcp().ramWord(0x408)); // T2: data LE
    TEST_ASSERT_EQUAL_UINT32(0x04030201, drv->mcp().ramWord(0x40C)); // T3: data LE
    TEST_ASSERT_EQUAL_UINT32(0x2BF, drv->mcp().lastSentId);
    TEST_ASSERT_EQUAL_UINT8(8, drv->mcp().lastSentDlc);
}

void test_send_failure_reports_false_through_the_callback()
{
    TEST_ASSERT_TRUE(drv->init());
    static const CanFrame *lastSeen = nullptr;
    static bool lastOk = true;
    drv->onSendFrame = [](const CanFrame &f, bool ok)
    {
        lastSeen = &f;
        lastOk = ok;
    };
    drv->mcp().txFail = true;
    CanFrame f;
    f.id = 0x045;
    TEST_ASSERT_FALSE(drv->send(f));
    TEST_ASSERT_FALSE(lastOk);
    TEST_ASSERT_EQUAL_PTR(&f, lastSeen);
}

// ── Pin 5: bus-off recovery, mirroring the 2515 one-second check ──

void test_bus_off_triggers_recovery()
{
    TEST_ASSERT_TRUE(drv->init());
    drv->mcp().setBusOff(true);
    fakeMillis += 1000; // the bus-off check is throttled to once per second
    CanFrame f;
    TEST_ASSERT_FALSE(drv->read(f)); // no frame, but the bus-off check runs
    TEST_ASSERT_EQUAL_UINT32(1, drv->recoveryCount());
}

void test_busoff_check_throttle_boundary_is_exact()
{
    TEST_ASSERT_TRUE(drv->init());
    TEST_ASSERT_EQUAL_UINT32(10, fakeMillis); // init cost: one delayMs(10)
    drv->mcp().setBusOff(true);
    CanFrame f;
    fakeMillis = 999; // 1 ms inside the 1 s check throttle
    TEST_ASSERT_FALSE(drv->read(f));
    TEST_ASSERT_EQUAL_UINT32(0, drv->recoveryCount());
    fakeMillis = 1000; // exactly at the throttle boundary
    TEST_ASSERT_FALSE(drv->read(f)); // no frame, but the bus-off check runs
    TEST_ASSERT_EQUAL_UINT32(1, drv->recoveryCount());
}

void test_bus_off_recovery_respects_the_cooldown()
{
    TEST_ASSERT_TRUE(drv->init());
    drv->mcp().setBusOff(true);
    fakeMillis += 1000;
    CanFrame f;
    TEST_ASSERT_FALSE(drv->read(f));
    TEST_ASSERT_EQUAL_UINT32(1, drv->recoveryCount());
    fakeMillis += 1000; // past the 1 s check throttle, inside the 3 s recovery cooldown
    TEST_ASSERT_FALSE(drv->read(f));
    TEST_ASSERT_EQUAL_UINT32(1, drv->recoveryCount());
    drv->mcp().setBusOff(true); // the bus is still down after the first recovery's reset
    fakeMillis += 3000;         // cooldown elapsed: the next bus-off read recovers again
    TEST_ASSERT_FALSE(drv->read(f));
    TEST_ASSERT_EQUAL_UINT32(2, drv->recoveryCount());
}

#include "drivers/mcp2518fd_regs.h"

// Empirical basis (Task 1 Step 0): LILYGO's shipped can.ino for the
// T-2CAN-FD (lines 67-70) reads MCP2518FD registers with the 2-byte SPI
// header  (READ << 4) | (addr >> 8),  addr & 0xFF  — proven working on THIS
// board. The Longan_CANFD dfs header pins the instruction values:
// RESET=0x00, READ=0x03, WRITE=0x02, and CAN_CLASSIC_MODE=0x06.

void test_instruction_constants_match_the_working_library() {
    TEST_ASSERT_EQUAL_UINT8(0x00, MCP2518_INSTRUCTION_RESET);
    TEST_ASSERT_EQUAL_UINT8(0x03, MCP2518_INSTRUCTION_READ);
    TEST_ASSERT_EQUAL_UINT8(0x02, MCP2518_INSTRUCTION_WRITE);
    TEST_ASSERT_EQUAL_UINT8(0x06, MCP2518_OPMODE_CLASSIC);
}

void test_spi_header_read_addr_0x001() {
    // READ 0x001 -> 0x30,0x01 (the exact bytes LILYGO's example puts on the wire)
    uint16_t h = mcp2518_spi_header(MCP2518_INSTRUCTION_READ, 0x001);
    TEST_ASSERT_EQUAL_HEX8(0x30, (h >> 8) & 0xFF);
    TEST_ASSERT_EQUAL_HEX8(0x01, h & 0xFF);
}

void test_spi_header_write_high_address() {
    // WRITE 0x400 (RAM base): byte0 = 0x20|0x04 = 0x24, byte1 = 0x00
    uint16_t h = mcp2518_spi_header(MCP2518_INSTRUCTION_WRITE, 0x400);
    TEST_ASSERT_EQUAL_HEX8(0x24, (h >> 8) & 0xFF);
    TEST_ASSERT_EQUAL_HEX8(0x00, h & 0xFF);
}

void test_spi_header_reset_is_all_zero() {
    uint16_t h = mcp2518_spi_header(MCP2518_INSTRUCTION_RESET, 0);
    TEST_ASSERT_EQUAL_UINT16(0x0000, h);
}

void test_spi_header_keeps_low_12_address_bits_only() {
    // Address bits above bit 11 are outside the 12-bit SPI address field.
    uint16_t h = mcp2518_spi_header(MCP2518_INSTRUCTION_READ, 0x1234);
    TEST_ASSERT_EQUAL_HEX8(0x32, (h >> 8) & 0xFF);
    TEST_ASSERT_EQUAL_HEX8(0x34, h & 0xFF);
}

void test_nbtcfg_500k_40m() {
    // 500 kbps @ 40 MHz: BRP=3 (10 TQ of 100 ns), NTSEG1=7, NTSEG2=2, SJW=1,
    // sample point 80%.
    TEST_ASSERT_EQUAL_HEX32(0x03060100, mcp2518_nbtcfg_500k_40m());
}

void test_dbtcfg_500k_40m() {
    // Classic mode: data-phase timing mirrors the nominal phase.
    TEST_ASSERT_EQUAL_HEX32(0x03060100, mcp2518_dbtcfg_500k_40m());
}


// ── Review fix C2: TXLARB/TXERR are event bits — a frame that lost
// arbitration but retransmitted successfully MUST count as sent ──

void test_send_succeeds_when_frame_survived_arbitration_loss()
{
    TEST_ASSERT_TRUE(drv->init());
    drv->mcp().txEvents = true;
    CanFrame f;
    f.id = 0x045;
    f.dlc = 8;
    memcpy(f.data, kFrameData, 8);
    TEST_ASSERT_TRUE(drv->send(f));
    TEST_ASSERT_EQUAL_UINT32(0x045, drv->mcp().lastSentId);
    TEST_ASSERT_EQUAL_UINT8(0, drv->consecutiveTxFailures());
}

// ── Review fix C3: RX FIFO depth 16 + overflow diagnostic ──

void test_rx_fifo_is_sixteen_messages_deep()
{
    TEST_ASSERT_TRUE(drv->init());
    TEST_ASSERT_EQUAL_UINT32(15, (drv->mcp().reg(0x05C) >> 24) & 0x1F); // FSIZE
}

void test_rx_overrun_is_counted_then_cleared()
{
    TEST_ASSERT_TRUE(drv->init());
    drv->mcp().setRxOverrun(true);
    CanFrame f;
    TEST_ASSERT_FALSE(drv->read(f)); // no frame, but the overrun flag is seen
    TEST_ASSERT_EQUAL_UINT32(1, drv->rxOverrunCount());
    TEST_ASSERT_FALSE(drv->read(f)); // flag was cleared: no double count
    TEST_ASSERT_EQUAL_UINT32(1, drv->rxOverrunCount());
}

// ── Review fix I2/M-c: dead-bus send times out and aborts the request ──

void test_send_timeout_aborts_the_request()
{
    TEST_ASSERT_TRUE(drv->init());
    drv->mcp().txHang = true;
    CanFrame f;
    f.id = 0x045;
    TEST_ASSERT_FALSE(drv->send(f));
    TEST_ASSERT_EQUAL_UINT32(0, drv->mcp().reg(0x050) & (1u << 9)); // TXREQ aborted
    TEST_ASSERT_EQUAL_UINT8(1, drv->consecutiveTxFailures());
}

int main()
{
    UNITY_BEGIN();
    RUN_TEST(test_init_writes_500k_40m_bit_timing_registers);
    RUN_TEST(test_init_requests_classic_mode_with_txq_enabled);
    RUN_TEST(test_init_fails_closed_when_mode_never_confirms);
    RUN_TEST(test_init_resets_the_chip_once);
    RUN_TEST(test_five_consecutive_send_failures_trigger_one_recovery);
    RUN_TEST(test_recovery_cooldown_boundary_is_exact);
    RUN_TEST(test_send_success_resets_the_failure_counter);
    RUN_TEST(test_read_without_a_frame_returns_false);
    RUN_TEST(test_read_returns_the_scripted_frame_intact);
    RUN_TEST(test_read_consumes_the_frame);
    RUN_TEST(test_filters_pass_only_matching_ids);
    RUN_TEST(test_no_filters_receive_everything);
    RUN_TEST(test_receive_all_mode_clears_the_filters);
    RUN_TEST(test_send_writes_the_classic_object_into_chip_ram);
    RUN_TEST(test_send_failure_reports_false_through_the_callback);
    RUN_TEST(test_bus_off_triggers_recovery);
    RUN_TEST(test_bus_off_recovery_respects_the_cooldown);
    RUN_TEST(test_busoff_check_throttle_boundary_is_exact);
    RUN_TEST(test_instruction_constants_match_the_working_library);
    RUN_TEST(test_spi_header_read_addr_0x001);
    RUN_TEST(test_spi_header_write_high_address);
    RUN_TEST(test_spi_header_reset_is_all_zero);
    RUN_TEST(test_spi_header_keeps_low_12_address_bits_only);
    RUN_TEST(test_nbtcfg_500k_40m);
    RUN_TEST(test_dbtcfg_500k_40m);
    RUN_TEST(test_send_succeeds_when_frame_survived_arbitration_loss);
    RUN_TEST(test_rx_fifo_is_sixteen_messages_deep);
    RUN_TEST(test_rx_overrun_is_counted_then_cleared);
    RUN_TEST(test_send_timeout_aborts_the_request);
    return UNITY_END();
}
