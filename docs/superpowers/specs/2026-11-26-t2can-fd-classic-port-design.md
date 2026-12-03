# T-2CAN-FD V1.0 适配设计：beta.12 功能上 FD 板（经典模式）— 2026-11-26

## 意图与为什么

Jordan 拿到了量产板 **LILYGO T-2CAN-FD V1.0**（官方 2026-04-10 发布的 FD 变体），
插在电脑 U 口上。目标：让 6.1.0-beta.12 的全部功能（界面、左滚轮 DND、右滚轮
按住、TX 分路）在这块板上运行。

## 已验证的硬件事实（2026-11-26 现场 + 官方仓库）

| 项 | 旧 T-2CAN（beta.12 现跑的） | T-2CAN-FD V1.0 |
|---|---|---|
| 主控 | ESP32-S3-WROOM-1U | ESP32-S3-WROOM-1U（**同款**；实测 rev 0.2、8MB PSRAM、40MHz 晶振） |
| 车辆 CAN（主） | TWAI GPIO7/6（X197 13/14） | **TWAI GPIO7/6——引脚相同** |
| 副 CAN 芯片 | MCP2515（SPI，CS=10，RST=9，INT=8，16MHz 晶振） | **MCP2518FD**（SPI，CS=10，INT=8，INT_0=9，INT_1=3） |
| 官方库 | arduino-mcp2515 | Longan_CANFD（Longan-Labs） |
| 刷机 | 串口板 | **U 口直连**（实测 esptool 识别 + 刷机成功） |

官方仓库：`github.com/xinyuan-lilygo/t-2can`（README + `libraries/private_library/pin_config.h` + `examples/can/can.ino`）。

## 方案（Jordan 选定：方案甲——经典模式适配）

新加硬件环境 `lilygo_t2can_fd`；写一个 **MCP2518FD 驱动，跑经典 CAN 模式**
（8 字节经典帧、经典仲裁/位时序），对外实现现有 `CanDriver` 接口，顶替
MCP2515 驱动的位置。TWAI 主通道不动。beta.12 功能层**零改动**。

选这条而不是：
- **完整 FD 模式**：Legacy 车总线是经典 CAN，FD 帧无用；需要重构 8 字节
  CanFrame 假设，工作量翻倍。FD 能力 dormant，保留以后的路。
- **直接用 Longan_CANFD 库**：接口与我们驱动体系不合；license 待查
  （GPL 红线纪律），只作参考文档。

## 关键设计决定（含裁定）

1. **移植不破冻**（Jordan 2026-11-26 认可执行）：免打扰冻结管的是「不改两个
   引擎与 TX 分路的行为」；本次两个引擎源文件逐字节不动，只新增驱动与板级
   接线。两引擎顶部的 FROZEN 说明继续有效。
2. **MCP2518FD 跑经典模式**：FD 模式不需要（Legacy 车 = 经典 CAN）。经典
   模式下 2518 收发 8 字节经典帧，与现有 CanFrame（dlc≤8）完全兼容。
3. **不复用 Longan_CANFD 代码**：license 未核，按 clean-room 纪律只参考其
   寄存器用法；驱动自写，接口对齐现有 `CanDriver`。
4. **RST 脚处理**：FD 板引脚 9 从 MCP2515_RST 变为 MCP2518_INT_0；2518 不需要
   那样的硬复位脚，`MCP2515_RST_PIN` 相关代码在新 env 下不编译。
5. **每轮 6 帧、1.5s 稳定时间等全部引擎常量原样**——冻结范围内，不是适配的
   可调项。

## 实施前必须核实的硬件未知项 —— ✅ 已核实（2026-11-26，原理图 `project/T-2Can-Fd_V1.0.pdf` 副本在 `docs/`）

原理图已读（文字层 + 高分辨率渲染逐区目检），板级结论：

- **板上有两条独立的 CAN 通道**，各配一颗隔离收发器 TD501MCAN（U=CANA、U1=CANB，各自独立隔离地 DGNDA/DGNDB + 120Ω 端接 RZ1/RZ2 + TVS），两个接线端子 P1/P2。输入电源端子支持 **+24V**（SY8303降压），另有 USB-C（VBUS→3.3V LDO）。
- **通道 A（CANA）= ESP32-S3 自己的 TWAI**：网络名 TXA_CAN/RXA_CAN（3.3V 侧）经 MS4553S 电平移位器到 5V 侧 CANA_TXD/CANA_RXD，进隔离收发器。**与现固件主通道功能、引脚（GPIO7/6，见官方 pin_config.h 的 CAN_TX 7 / CAN_RX 6）完全一致。**
- **通道 B（CANB）= MCP2518FD**（SPI：SCK/SDI/SDO/nCS，官方 pin_config.h：CS=10、INT=8、INT_0=9、INT_1=3）→ 隔离收发器 → CANB 端子。**晶振 = 40MHz**（原理图网络「X1 40MHZ±10ppm」紧邻该控制器；旧板 2515 的 16MHz 晶振属于经典版图页，不在此板）。
- 已知小疑问（不阻塞）：原理图网络表还出现了 18 脚「MCP2515 族」带 16MHz 晶振的图形页——属于两种板型共用图页的经典版部分；官方 README 明确 FD 版 CAN 芯片 = MCP2518，官方例程也只驱动 `mcp2518fd Can_A(MCP2518_CS)`。实施时以 pin_config.h + 官方例程为准。
- 驱动适配的输入参数：**MCP2518FD 参考时钟 = 40MHz**（旧 2515 是 16MHz——位时序表必须按 40MHz 重算，不能沿用）。

结论：**只需新增一颗芯片的驱动（MCP2518FD，经典模式、40MHz 参考）**，其余与设计一致。

## 实施路径（供 writing-plans 展开）

1. **Task 0 硬件核实**：原理图 + 上电探 SPI（或刷官方 can 例程冒烟），确认
   2518 颗数 / 晶振 / 接线；结论写进本文件。
2. **Task 1 环境**：`platformio.ini` 加 `env:lilygo_t2can_fd`（board
   esp32s3box 同族；引脚宏：TWAI 7/6 原样，MCP2518_CS=10，无 RST）。
3. **Task 2 驱动**（TDD）：`mcp2518fd_driver.h` 实现 `CanDriver`（init→
   经典模式 500k、read、send、恢复）；SPI 事务层用 mock 做 native 测试
   （仿 `native_mcp2515_recovery` 模式）：初始化序列、经典帧 packing、
   counter/行为与 2515 驱动语义一致。
4. **Task 3 接线**：`src/main.cpp` 按 env 选驱动；`dash` 层零改动。
5. **Task 4 台架点亮**：U 口直刷 → 冒烟（收发各一帧）→ beta.12 全功能在
   FD 板上运行（两引擎各测一轮）。
6. **Task 5 资产**：`LILYGO-T-2CAN-FD_v6.1.0-beta.12_*` 命名（与旧板资产区分）
   + README + 镜像自检（zlib 解压断言）。

## 非目标

- FD 帧（64 字节）收发——dormant。
- 两个引擎的行为、常量、闸门——冻结。
- 旧 T-2CAN（经典版）的任何改动。

## 留给实现者的

Task 0 的三个未知项答案；2518 经典模式的位时序参数（按核实后的晶振算）；
驱动细节（错误计数、恢复流程）对齐现有 MCP2515 驱动的语义。
