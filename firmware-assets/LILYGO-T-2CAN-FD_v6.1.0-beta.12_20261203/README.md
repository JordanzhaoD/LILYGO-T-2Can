# 固件资产 LILYGO-T-2CAN-FD v6.1.0-beta.12（2026-12-03）— beta.12 全功能适配 T-2CAN-FD V1.0 板

**uiBuildId**: `6.1.0-beta.12-lilygo_t2can_fd-dbac54a1d40f-2026-12-03T10:29:45Z`（从发布二进制回读，非手抄）
**分支**: `t2canfd-classic-port`（`dbac54a`）· **功能层**: 与已实车验证的 beta.12（旧板）完全一致，两引擎逐字节未动（冻结不破）

## 这是什么

LILYGO **T-2CAN-FD V1.0**（量产 FD 变体板，ESP32-S3-WROOM-1U N16R8）专用固件。把 6.1.0-beta.12 的全部功能——界面（含总线 2 诊断/服务模式/拨杆测试/嗅探）、左滚轮 DND、右滚轮按住免打扰、TX 分路——搬到这块板上。

与旧板（经典版 T-2Can）的唯一区别在驱动层：

| | 旧板 env:lilygo_t2can_dual | FD 板 env:lilygo_t2can_fd |
|---|---|---|
| 主通道（车辆 CAN） | TWAI GPIO7/6 | TWAI GPIO7/6（**引脚相同**） |
| 副通道芯片 | MCP2515（SPI，16MHz） | **MCP2518FD（SPI，40MHz，经典 CAN 2.0 模式）** |
| 副通道引脚 | CS=10, RST=9, INT=8 | CS=10, **无 RST（脚 9 = MCP2518 INT_0，不碰）**, INT=8 |
| CPU / flash 配置 | 240MHz / 16MB | **同款 240MHz / 16MB**（sdkconfig 已提交镜像） |
| FD 帧 | — | 不用（Legacy 车是经典 CAN；FD 能力休眠保留） |

驱动实现：`include/drivers/mcp2518fd_core.h`（协议逻辑，29 钉 native 测试对着字节级虚拟芯片）+ `espidf_mcp2518fd.h`（IDF SPI 传输）+ `mcp2518fd_driver.h`（CanDriver 包装，与 2515 驱动语义逐条对齐）。位时序 = 500kbps@40MHz（10 TQ，采样点 80%）。

**本构建含独立终审修复波（全部先钉失败测试再修）**：

1. 总线 2 WebUI 功能集（此前 FD 构建静默缺失）——`/bus2_ids`、`/service_mode`、`/stalk_test`、`/burst`、`/status` 的 `can2*` 字段全部在位（镜像自检已钉）。
2. 发送成功判定改为「TXREQ 清零且未中止」——仲裁丢失后重传成功不再误判为失败（否则冻结引擎会在竞争总线上 2 帧即误 disarm）。
3. 副通道 RX FIFO 1 深 → **16 深**，溢出计数进 `/status` 的 `can2RxDropped`（活总线丢帧从此可见）。
4. 发送轮询改紧轮询（成功路径 ~0.1ms 级），死总线超时 25ms 并自动中止挂起请求。
5. sdkconfig 镜像旧板（240MHz/16MB；此前默认配置曾静默按 160MHz/2MB 构建）。

## 桌面冒烟证据

- **b77f881 构建**（修复波前）已 U 口直刷实证：完整启动序列 `ESP32 TWAI ready @ 500k` → `CAN B (MCP2518FD classic) ready @ 500k`；`eflg=0x00`（MCP2518 TREC 旗标零错误）；heap 8.4MB；无重启循环；AP `Atlas-FSD` @ 100.100.1.1。
- **dbac54a 构建**（本资产）：门禁 771/771 native 全绿（双滚轮冻结套件零回归）+ 双 env（FD/DUAL）全量构建 SUCCESS；启动路径与 b77f881 无差异，**板子回插后复刷复验**（见下）。

## 刷机

**首次 / 换板（U 口直连）**：
```bash
pio run -e lilygo_t2can_fd -t upload        # 或 esptool 写 full_merged.bin 到 0x0
```
**OTA（车机网络内）**：WebUI 升级页上传 `LILYGO-T-2CAN-FD_v6.1.0-beta.12_ota_app.bin`（POST /update + `X-File-Name` 头，与旧板流程一致）。

⚠ 这套资产只适用于 **T-2CAN-FD V1.0**。经典版 T-2Can 用 `firmware-assets/6.1.0-beta.12_20261126/`（芯片不同，不可互刷）。

## 验收（待 Jordan）

1. 板子回插 U 口 → 重刷本资产 → 串口核对两条 ready 行 + `system_status` 里 firmware/build 与 uiBuildId 一致。
2. 装车实测：两轮免打扰各至少一次清除 + 状态栏横条正确 + 无红轮。
3. 车上看 `/status` 的 `can2RxDropped` 应保持 0（若增长 = 副通道在丢帧，回来找我）。
4. 台架建议（装车前可选）：第二个 CAN 节点持续发流量，对比 `/bus2_ids` rx 计数与节点 tx 计数估丢帧率；竞争总线上 `txerr` 恒 0。

## 镜像自检（8/8 绿）

merged 0x0=0xE9（bootloader 偏移正确）；ota/merged 双 uiBuildId=dbac54a（从二进制回读）；UI gzip blob zlib 解压 228KB 且含 `wheelDndDiag`/`rightWheelPressDiag`/`pressInFlight` 合约键；总线 2 路由与 `can2RxDropped` 字段在镜像中实证在位；`CAN B (MCP2518FD classic) ready` 打印在镜像中。
