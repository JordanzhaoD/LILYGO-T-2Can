# 固件资产 LILYGO-T-2CAN-FD v6.1.0-beta.12（2026-12-03）— beta.12 全功能适配 T-2CAN-FD V1.0 板

**uiBuildId**: `6.1.0-beta.12-lilygo_t2can_fd-b77f8816ba1c-2026-12-03T09:26:23Z`
**分支**: `t2canfd-classic-port`（`b77f881`）· **功能层**: 与已实车验证的 beta.12（旧板）完全一致，零改动

## 这是什么

LILYGO **T-2CAN-FD V1.0**（量产 FD 变体板，ESP32-S3-WROOM-1U N16R8）专用固件。把 6.1.0-beta.12 的全部功能——界面、左滚轮 DND、右滚轮按住免打扰、TX 分路——搬到这块板上。**免打扰冻结不破**：两个引擎源文件逐字节未动。

与旧板（经典版 T-2Can）的唯一区别在驱动层：

| | 旧板 env:lilygo_t2can_dual | FD 板 env:lilygo_t2can_fd |
|---|---|---|
| 主通道（车辆 CAN） | TWAI GPIO7/6 | TWAI GPIO7/6（**引脚相同**） |
| 副通道芯片 | MCP2515（SPI，16MHz） | **MCP2518FD（SPI，40MHz，跑经典 CAN 2.0 模式）** |
| 副通道引脚 | CS=10, RST=9, INT=8 | CS=10, **无 RST（脚 9 = MCP2518 INT_0，不碰）**, INT=8 |
| FD 帧 | — | 不用（Legacy 车是经典 CAN；FD 能力休眠保留） |

驱动实现：`include/drivers/mcp2518fd_core.h`（协议逻辑，native 24 钉测试对着字节级虚拟芯片）+ `espidf_mcp2518fd.h`（IDF SPI 传输）+ `mcp2518fd_driver.h`（CanDriver 包装，与 2515 驱动语义逐条对齐：软件过滤、5 连败恢复 3 秒冷却、1 秒 Bus-Off 检查）。位时序 = 500kbps@40MHz（10 TQ，采样点 80%，`NBTCFG/DBTCFG=0x03060100`）。

## 桌面冒烟证据（2026-12-03，板在 U 口）

- `pio run -t upload` 直刷 SUCCESS（hash 校验通过）
- 完整启动序列：`ESP32 TWAI ready @ 500k` → `CAN B (MCP2518FD classic) ready @ 500k`
- `can_status`：`eflg=0x00`（MCP2518 TREC 旗标字节零错误）；`system_status`：heap 8.4MB，40.2°C，无重启循环
- AP：`Atlas-FSD` @ 100.100.1.1，WebUI 正常起
- 门禁：761/761 native 全绿（含双滚轮冻结套件零回归）

## 刷机

**首次 / 换板（U 口直连）**：
```bash
pio run -e lilygo_t2can_fd -t upload        # 或 esptool 写 full_merged.bin 到 0x0
```
**OTA（车机网络内）**：WebUI 升级页上传 `LILYGO-T-2CAN-FD_v6.1.0-beta.12_ota_app.bin`（POST /update + `X-File-Name` 头，与旧板流程一致）。

⚠ 这套资产只适用于 **T-2CAN-FD V1.0**。经典版 T-2Can 用 `firmware-assets/6.1.0-beta.12_20261126/`（芯片不同，不可互刷）。

## 验收（待 Jordan）

装车实测：两轮免打扰各至少一次清除 + 状态栏横条正确 + 无红轮。MCP2518 的 TREC 错误旗标在 WebUI bus-2 诊断里持续为 0。

## 镜像自检（7/7 绿）

merged 0x0=0xE9（bootloader 偏移正确）；ota/merged 双 uiBuildId=b77f881；UI gzip blob zlib 解压 228KB 且含 `wheelDndDiag`/`rightWheelPressDiag`/`pressInFlight`/`runtimeBlock` 四合约键；镜像含 `CAN B (MCP2518FD classic) ready` 打印。
