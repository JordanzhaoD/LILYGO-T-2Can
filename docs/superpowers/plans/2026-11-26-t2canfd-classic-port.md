# T-2CAN-FD V1.0 经典模式适配实施计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 让 6.1.0-beta.12 全部功能（界面、左滚轮 DND、右滚轮按住、TX 分路）在 LILYGO T-2CAN-FD V1.0 板上运行——MCP2518FD（经典模式）替换 MCP2515 作为副通道，主通道 TWAI 引脚不变。

**Architecture:** 新硬件环境 `lilygo_t2can_fd`（镜像 `lilygo_t2can_dual` 的框架与 flags，TWAI GPIO7/6 原样）+ 自包含 IDF 驱动 `espidf_mcp2518fd.h`（纯逻辑部分拆到 `mcp2518fd_regs.h` 供 native 测试）+ `CanDriver` 包装类。功能层（dashboard、两个免打扰引擎、TX 分路逻辑）零改动——免打扰冻结不破。

**Tech Stack:** ESP-IDF（纯 IDF，无 Arduino——Longan_CANFD 库用不了），PlatformIO 新 env，Unity native 测试，ESPTOOL 经 U 口直刷。

**Spec:** `docs/superpowers/specs/2026-11-26-t2can-fd-classic-port-design.md`

## Global Constraints

- 免打扰冻结（2026-11-26）：两个滚轮引擎（`dash_legacy_wheel_045_dnd.h` / `dash_legacy_wheel_045_press.h`）、它们的 tick 闸门、TX 分路行为**零改动**。本次只动驱动层与板级接线。
- 硬件常量（官方 `pin_config.h` 为准）：TWAI TX=GPIO7 RX=GPIO6；MCP2518FD SPI：CS=10、SCLK=12、MOSI=11、MISO=13、INT=8（INT_0=9、INT_1=3 留置）；**无 RST 脚**（旧板的 `MCP2515_RST_PIN=9` 在 FD 板是 INT_0，不复位不翻转）。
- **MCP2518FD 晶振 = 40MHz**（原理图 X1 40MHZ±10ppm）；目标：经典 CAN 500kbps，采样点约 80%（TQ=100ns，10 TQ/位：BRP=3、NTSEG1=7、NTSEG2=2、SJW=1）。
- 经典模式 = 8 字节标准帧，与现有 `CanFrame`（dlc≤8、11 位 ID）兼容；FD 帧不在范围内。
- 驱动语义对齐 `ESP32_MCP2515Driver`：500kbps 初始化、`setFilters`、接收模式、连续 5 次 TX 失败 → 恢复（3 秒冷却）、Bus-Off 检查。
- 驱动数据手册：`docs/reference-mcp2518fd-datasheet.pdf`（§SPI 协议 = 头格式与指令；寄存器表 = 各 SFR 地址与 REQOP 值）。SPI 头格式的实证参考 = LILYGO 官方例程 `can.ino`（板上验证过的读写时序，见 Task 1）。
- ESP 构建走 `IDF_MAINTAINER=1 pio run -e …`；板子在 U 口（`/dev/cu.usbmodem21101`），esptool 直刷已验证可行。

## Review Focus

1. **MCP2518FD SPI 头格式错误 → 整板静默**：头构建（指令位+12 位地址）必须用官方 `can.ino` 实证过的模式钉死（READ = `(0x01<<4)|(addr>>8)`, `(addr&0xFF)`），native 测试逐字节断言 → Task 1。
2. **40MHz 位时序算错 → 总线不通**：NBTCFG/DBTCFG 的计算函数要有 native 测试钉住 500k@40MHz 的确切寄存器值 → Task 1。
3. **驱动恢复语义与 2515 不一致 → 副通道悄悄死掉**：连续失败计数、3 秒冷却、Bus-Off 恢复要与 `ESP32_MCP2515Driver` 逐条对照 → Task 2 测试 + Review Focus 自查。
4. **免打扰冻结被破**：全分支 diff 不得触碰两个引擎文件与 tick 闸门；每次提交后跑双滚轮 native 套件确认零回归 → 每 Task 验证步 + Task 5 全量门禁。
5. **env 镜像不全（framework/flags 漏项）→ 功能在 FD 板上静默缺失**：env 从 `lilygo_t2can_dual` 逐行镜像，仅替换 CAN 芯片相关 flags；ESP 全量构建 + 冒烟日志核对 → Task 3/4。

---

### Task 1: MCP2518FD 纯逻辑模块（SPI 头 + 位时序寄存器值，native TDD）

**Files:**
- Create: `include/drivers/mcp2518fd_regs.h`
- Create: `test/test_native_mcp2518fd/test_mcp2518fd_regs.cpp`
- Modify: `platformio.ini`（加 `env:native_mcp2518fd`，`test_filter = test_native_mcp2518fd`，模式镜像 `native_right_wheel_press`）

**Interfaces:**
- Produces（Task 2 依赖）：
  - `constexpr uint16_t mcp2518_spi_header(uint8_t ins, uint16_t addr)`——16 位 SPI 头：指令 `ins` 占位 [15:14] 之外的实现按实证时序（见下），具体位排布以「实证向量钉死」为准。
  - `constexpr uint32_t mcp2518_nbtcfg_500k_40m()` → `0x03060100`（BRP=3、NTSEG1=7、NTSEG2=2、SJW=1）
  - `constexpr uint32_t mcp2518_dbtcfg_500k_40m()` → `0x03060100`
  - `constexpr uint8_t MCP2518_INSTRUCTION_RESET = 0x00;`、`READ = 0x01;`、`WRITE = 0x02;`（值以数据手册/官方例程为准，Task 1 第一步核对）

**Interfaces:**
- Consumes: 无（纯函数）。

- [ ] **Step 0: 取证钉底**

读 `docs/reference-mcp2518fd-datasheet.pdf` 的 SPI 协议章（§SPI）与官方例程 `/tmp/beta12-social/../can.ino`（或重新拉取 `raw.githubusercontent.com/xinyuan-lilygo/t-2can/main/examples/can/can.ino`，67–70 行 = 实证 READ 时序）。把「READ 地址 0x001 的两字节头」的期望字节记进测试（实证模式：`(READ<<4)|(addr>>8)`、`(addr&0xFF)` → 地址 0x001 → `0x10,0x01`）。若数据手册给出不同位排布，以手册为准并在提交信息里说明。

- [ ] **Step 1: 写失败测试**

```cpp
// test_mcp2518fd_regs.cpp 关键断言（全套钉子清单）：
// 1) SPI 头逐字节（READ 地址 0x001 → 0x10,0x01；WRITE 地址 0x400 → 头字节）
// 2) NBTCFG/DBTCFG 500k@40MHz = 0x03060100
// 3) RESET 指令常量 = 0x00（与数据手册核对）
// 4) 经典模式 REQOP 常量与数据手册一致（写入 C1CON 的值）
void test_spi_header_read_addr_0x001() {
    uint16_t h = mcp2518_spi_header(MCP2518_INSTRUCTION_READ, 0x001);
    TEST_ASSERT_EQUAL_HEX8(0x10, (h >> 8) & 0xFF);
    TEST_ASSERT_EQUAL_HEX8(0x01, h & 0xFF);
}
void test_nbtcfg_500k_40m() {
    TEST_ASSERT_EQUAL_HEX32(0x03060100, mcp2518_nbtcfg_500k_40m());
}
// …（其余断言同型：每个 Produces 项至少一条）
```

- [ ] **Step 2: 跑测试确认失败**

Run: `pio test -e native_mcp2518fd`
Expected: 编译失败（`mcp2518_spi_header` 等未定义）

- [ ] **Step 3: 实现 `mcp2518fd_regs.h`**

头文件只含上述纯函数/常量 + `#pragma once` + `<stdint.h>`。位排布若与实证向量冲突，按 Task 1 Step 0 的取证结论改测试并在提交信息说明。

- [ ] **Step 4: 跑测试全绿**

Run: `pio test -e native_mcp2518fd`
Expected: 全 PASS

- [ ] **Step 5: 提交**

```bash
git add include/drivers/mcp2518fd_regs.h test/test_native_mcp2518fd platformio.ini
git commit -m "feat(t2canfd): MCP2518FD SPI header + 500k@40M bit-timing constants (native-tested)"
```

### Task 2: MCP2518FD 寄存器级驱动 + CanDriver 包装（native TDD + ESP 编译）

**Files:**
- Create: `include/drivers/espidf_mcp2518fd.h`（低层类 `MCP2518FD`：SPI 事务 + 寄存器/RAM 访问，ESP 构建用）
- Create: `include/drivers/mcp2518fd_driver.h`（`CanDriver` 包装类 `ESP32_MCP2518FDDriver`，镜像 `ESP32_MCP2515Driver` 语义）
- Modify: `platformio.ini`（`env:lilygo_t2can_fd` 若采用 IDF 源文件路径 include 方式则随 Task 3 一并验证）
- Test: `test/test_native_mcp2518fd/test_mcp2518fd_driver.cpp`

**Interfaces:**
- Consumes: Task 1 的全部 Produces；`include/drivers/can_driver.h` 的 `CanDriver`（init/setFilters/enableInterrupt/read/send + `onSendFrame` 回调 + `kSupportsISR`）。
- Produces（Task 3 依赖）：
  - `class ESP32_MCP2518FDDriver : public CanDriver`，构造 `explicit ESP32_MCP2518FDDriver(uint8_t csPin)`；`kSupportsISR = false`；`setReceiveAllMode()`；`recoveryCount()` / `consecutiveTxFailures()`。
  - native 侧：逻辑经可注入的 SPI 访问缝测试（`MCP2518FD` 模板的 SPI 收发函数可被子类覆盖，或拆出「纯决策」小类——实现者选一种，但测试必须覆盖下述行为钉）。

**行为钉（native 测试，全部 TDD）**：
1. `init()` 序列：RESET 指令 → 配置模式 → 写 NBTCFG/DBTCFG（=Task 1 常量）→ 写 TXQ/RX FIFO 使能 → 请求经典模式 → 等待 OPMODE 确认（带超时 fail-closed）。
2. 连续 5 次 `send` 失败 → 触发恢复（重置+重配），`recoveryCount()` 加一，冷却期内不再触发（3 秒，时间可注入）。
3. `read` 无帧返回 false；有帧返回 `CanFrame`（id/dlc/data 正确，含 FD 芯片 RAM 读出的字节序处理）。
4. `setFilters` 语义：2518 驱动采用「接收全部 + 软件过滤」——`read()` 只返回 `setFilters` 给出的 id 集合内的帧（与 2515 的硬件过滤行为对齐，软件实现；`filterCount_==0` 时收全部）。
5. Bus-Off：错误标志含 Bus-Off → 1 秒内触发恢复（镜像 2515 `checkBusOff`）。

- [ ] **Step 1: 写失败测试**（上述 5 钉 + 恢复冷却边界）
- [ ] **Step 2: 跑确认失败**（`pio test -e native_mcp2518fd` → 编译错/断言红）
- [ ] **Step 3: 实现** `espidf_mcp2518fd.h`（SPI 访问：IDF 侧用 `spi_master` 或直接寄存器——**与 `espidf_mcp2515.h` 同法**，先读它）+ `mcp2518fd_driver.h` 包装
- [ ] **Step 4: 跑全绿**（`pio test -e native_mcp2518fd -e native_mcp2515_recovery`——顺带确认 2515 恢复套件零回归）
- [ ] **Step 5: 提交** `feat(t2canfd): MCP2518FD classic-mode driver behind CanDriver (native-tested)`

### Task 3: 硬件环境 `lilygo_t2can_fd` + main.cpp 接线（ESP 编译门禁）

**Files:**
- Modify: `platformio.ini`（加 `env:lilygo_t2can_fd`：**逐行镜像** `env:lilygo_t2can_dual`，仅改：`-DDRIVER_T2CAN_FD`、`-DPIN_CAN_CS=10`（不变）、**删除** `-DMCP2515_RST_PIN=9`、`-DMCP_CRYSTAL_FREQ=MCP_16MHZ` 替换为 `-DMCP2518_CRYSTAL_HZ=40000000`；其余 flags——`-DDRIVER_T2CAN_DUAL`、`-DTWAI_TX_PIN=GPIO_NUM_7`、`-DTWAI_RX_PIN=GPIO_NUM_6`、队列长度、dashboard/界面 flags——**原样保留**）
- Modify: `src/main.cpp`（`DRIVER_T2CAN_FD` 分支：副通道 `appDriverSecondary = make_unique<ESP32_MCP2518FDDriver>(PIN_CAN_CS)`；该分支**不含** `MCP2515_RST_PIN` 翻转代码；主通道 TWAI 与所有 tick 闸门原样）

**Interfaces:**
- Consumes: Task 2 的 `ESP32_MCP2518FDDriver`；现有 `appSetup<TWAIDriver>()` 主通道装配。
- Produces: `env:lilygo_t2can_fd` 可编译可运行的全功能固件。

- [ ] **Step 1: env + 接线实现**（镜像 env；`main.cpp` 增加 `#ifdef DRIVER_T2CAN_FD` 装配分支，镜像 `appSetup<MCP2515Driver>`/`ESP32_MCP2515Driver` 的现有分支结构）
- [ ] **Step 2: 验证**

Run: `pio test -e native_legacy_wheel_045_dnd -e native_right_wheel_press -e native_dashboard && IDF_MAINTAINER=1 pio run -e lilygo_t2can_fd`
Expected: native 全绿 + ESP 构建 SUCCESS（冻结不破的证明）

- [ ] **Step 3: 提交** `feat(t2canfd): lilygo_t2can_fd env + MCP2518FD driver wiring (freeze untouched)`

### Task 4: U 口冒烟（板子在手）

- [ ] **Step 1: 刷机**（`esptool.py --port /dev/cu.usbmodem21101 --baud 460800 write_flash` 按分区表，或 `pio run -e lilygo_t2can_fd -t upload`——S3 原生 USB 已验证可刷）
- [ ] **Step 2: 串口日志核对**（`/dev/cu.usbmodem21101`，115200）：TWAI 初始化 OK；MCP2518 初始化 OK（经典模式确认，仿官方例程的 chip-check 打印）；无异常重启
- [ ] **Step 3: WebUI 可达**（板子 WiFi AP/STA）+ 状态栏两条横条出现（左滚轮横条=运行中；右滚轮横条=运行中）
- [ ] **Step 4: 若 TWAI 引脚存疑**（原理图低分辨率下 TXD_CAN 的 GPIO 归属读过两个版本）：串口日志 + 示波/收发器验证；pin_config.h（CAN_TX 7 / CAN_RX 6）为主假设
- [ ] **Step 5: 结论写进 Task 6 的 README**

### Task 5: 全量门禁 + 冻结回归证明

- [ ] **Step 1:** `pio test` 全 native 环境（重点：双滚轮套件零回归）
- [ ] **Step 2:** `/status` 的 `wheelDndDiag` / `rightWheelPressDiag` 键集与界面读取键比对（既有合约测试自动跑）
- [ ] **Step 3: 提交任何遗留改动**

### Task 6: 发布资产（版本 6.1.0-beta.12，板型区分命名）

- [ ] **Step 1:** 资产目录 `firmware-assets/LILYGO-T-2CAN-FD_v6.1.0-beta.12_2026xxxx/`：ota_app / full_merged / bootloader / partitions / ota_data + SHA256SUMS + README（镜像自检含 zlib 解压断言；uiBuildId 戳确认）
- [ ] **Step 2:** latest 指针**不覆盖**旧板（两块板并存，各留各的 latest 或按日期命名——实施者按当时情况选并记入 README）
- [ ] **Step 3:** 提交 + push（`release(t2canfd): T-2CAN-FD v6.1.0-beta.12 assets`）

**验收**：Jordan 在 FD 板上实测两轮免打扰各至少一次清除 + 状态栏正确 + 无红轮。
