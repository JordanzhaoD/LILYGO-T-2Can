#include <unity.h>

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

int main()
{
    UNITY_BEGIN();
    RUN_TEST(test_instruction_constants_match_the_working_library);
    RUN_TEST(test_spi_header_read_addr_0x001);
    RUN_TEST(test_spi_header_write_high_address);
    RUN_TEST(test_spi_header_reset_is_all_zero);
    RUN_TEST(test_spi_header_keeps_low_12_address_bits_only);
    RUN_TEST(test_nbtcfg_500k_40m);
    RUN_TEST(test_dbtcfg_500k_40m);
    return UNITY_END();
}
