# S3 极简路由（ESP32-S3 Budget Router）

**一块约 ¥15–20 的 ESP32‑S3 小板，一根 USB‑C 线，一台能用的 2.4 GHz Wi‑Fi NAT 路由器。**

[![License: MIT](https://img.shields.io/badge/license-MIT-0d6b52.svg)](LICENSE)
![ESP-IDF](https://img.shields.io/badge/ESP--IDF-6.1.1-1b2b27.svg)
![Target](https://img.shields.io/badge/target-ESP32--S3-e3a34a.svg)
[![Build firmware](https://github.com/Auka114514/esp32s3-budget-router/actions/workflows/build.yml/badge.svg?branch=main)](https://github.com/Auka114514/esp32s3-budget-router/actions/workflows/build.yml)

> **30 秒版本**：给开发板刷入固件 → 上电 → 连接开放热点 `S3-Router-Setup` → 浏览器打开 `http://192.168.77.1` → 选上游 Wi‑Fi、设下游 Wi‑Fi 和密码 → 保存重启，开始上网。

> **先说边界**：这是 **2.4 GHz、单射频、IPv4** 的 **Wi‑Fi → Wi‑Fi NAT 路由器**（可理解为“可配置、可管理的中继/随身路由”），不是千兆路由器，也不是 OpenWrt 的替代品。本项目已通过编译和本地 UI 冒烟测试，**尚未在真实 ESP32‑S3 板上做射频、吞吐和长时间稳定性验证**，详见[验证状态](#验证状态)。

![S3 极简路由架构：上游 Wi-Fi 经 STA 进入 ESP32-S3，经 lwIP NAPT 后由 SoftAP 提供给下游客户端](docs/images/architecture.svg)

## 为什么能做到“极低成本”

- **只用一块现成的 ESP32‑S3 开发板**：不需要外接网卡、屏幕、天线、电平转换或杜邦线。
- **USB 5V 供电即可**：旧手机充电头、充电宝、电脑 USB 口都能用。
- **配置全靠板载 Wi‑Fi**：首次上电开放一个配置热点；设定好后自动变成带密码的下游 Wi‑Fi。
- **没有外部服务依赖**：网页、DNS 选项、DHCP、NAT、重连逻辑都在固件里，离线可配置。

一块 **ESP32‑S3 SuperMini / ESP32‑S3‑Zero 类开发板（4 MB Flash、板载 2.4 GHz 天线、USB‑C）** 就够。PSRAM 不是必需的，本固件也暂未使用它。

## 物料清单（BOM）

| 物料 | 最低建议 | 参考价（2026‑12 公开报价） |
| --- | --- | --- |
| ESP32‑S3 开发板 | 4 MB Flash、2.4 GHz 板载天线、USB‑C；ESP32‑S3 SuperMini 或 ESP32‑S3‑Zero | 国内 SuperMini 约 **¥14–20**；Waveshare S3‑Zero 约 **¥29–43** |
| USB‑C 数据线 | 刷机需要数据线；日常供电只要求线材能通过 5V | 有现成的可省；新购约 ¥0–8 |
| 5V USB 电源适配器 | 建议 ≥ 1 A；旧手机充电头即可 | 有现成的可省；新购约 ¥5–15 |
| **合计** | 不含外壳、运费 | **利用现有线/充电头约 ¥14–20；全部新购约 ¥20–45** |

> 价格为 2026‑12‑17 查询到的公开页面/搜索报价，不含运费，会随店铺和批次波动，不构成采购报价。来源：[ESPboards（$5 目录价，2026‑09）](https://www.espboards.dev/blog/esp32-super-mini-comparison/)、[Waveshare ESP32‑S3‑Zero（$5.49–$7.99）](https://www.waveshare.com/esp32-s3-zero.htm)、[Waveshare 中文站](https://www.waveshare.net/left_column/IoT-Short-Range.htm#1)、[淘宝 SuperMini 搜索结果（¥14–17.5）](https://guangtao.taobao.com/product-c8131aa769ab25ab52de0a3975a34fb2b99fb8c544b3d612f8521d258e7d6738.html)。

## 功能

- AP+STA 同时工作，**lwIP IPv4 NAPT** 让下游客户端经上游 Wi‑Fi 访问互联网
- 下游 SoftAP：**WPA2‑PSK**、DHCP Server、可配置最大客户端数（默认 8）
- 首次配置开放热点 `S3-Router-Setup`；保存配置并重启后，该开放热点自动消失
- 全离线中文管理页（内嵌于固件、无 CDN/外链）：
  - 扫描附近 2.4 GHz Wi‑Fi 并点击填入 WAN
  - 查看上游 IP / 网关 / DNS / 信号 / 信道、下游客户端数、NAPT 状态、运行时间、可用内存
  - 修改上游、下游 Wi‑Fi 及管理员密码（密码框留空表示保持不变）
  - “恢复出厂设置”与管理员登录
- 配置保存在 NVS，重启自动恢复
- 上游断开后自动重连（1、2、4、8、16、30 秒退避）；重新获取租约后自动重新启用 NAPT
- DNS 跟随上游 DHCP；上游没有下发 DNS 时使用可配置的备用 DNS

## 它是路由器，但有以下边界

| 能做 | 不能做 / 未实现 |
| --- | --- |
| 用现有 2.4 GHz Wi‑Fi 作 WAN，经 NAT 给下游设备提供 IPv4 上网 | 5 GHz、Wi‑Fi 6、双频并发 |
| 下游 WPA2‑PSK、DHCP、DNS 下发、NAPT、断线重连 | 有线 WAN、PPPoE 拨号、WPA2‑Enterprise、IPv6、VPN |
| 中文网页配置、扫描上游、状态查看、恢复出厂 | 端口映射 UI、QoS、UPnP、防火墙、定时重启、OTA、Captive Portal |

更关键的是：**只有一颗 2.4 GHz 射频**，AP 和 STA 必须工作在同一个信道并分时收发。实际 TCP 吞吐会明显低于“纯 STA”或“纯 AP”的板级指标，延迟也会随上下游流量、环境和客户端数量变化。它适合物联网、备用网络、轻量浏览和折腾；**不要把它当作家庭主路由的性能替代品**。

固定下游网段为 **192.168.77.0/24**，网关为 `192.168.77.1`。如果上游 Wi‑Fi 也用 `192.168.77.0/24`（很少见），会发生网段冲突，需要先修改上游 LAN 网段。

## 快速开始

### 1. 准备

- 一块 ESP32‑S3 开发板（见 [硬件与采购](docs/hardware.md)）
- 能传数据的 USB‑C 线（只充电的线无法刷机）
- 一台 2.4 GHz 上游 Wi‑Fi（手机热点或现有路由器；上游必须有 DHCP）

### 2. 刷入固件

从 [Releases](https://github.com/Auka114514/esp32s3-budget-router/releases/latest) 下载合并镜像 `esp32s3-budget-router-v1.0.0.bin`，在电脑上用 esptool 刷到 **0x0**。ESP-IDF 6.x 自带 esptool v5 的写法：

```powershell
python -m esptool --chip esp32s3 --port COM5 --baud 460800 write-flash 0x0 esp32s3-budget-router-v1.0.0.bin
```

较旧的 esptool v4 把命令写成 `esptool.py ... write_flash ...`，参数含义相同。Windows 用 `COM5` 这类端口名；Linux 通常是 `/dev/ttyACM0` 或 `/dev/ttyUSB0`；macOS 是 `/dev/cu.usbmodem...`。

如果找不到端口或连接失败：按住板子的 **BOOT** 键、点按 **RESET**、再松开 BOOT，然后重试。合并镜像包含 bootloader、分区表和 app，刷完后按 RESET。

### 3. 首次配置

1. 把板子接到 **5V USB 电源**（手机充电头即可），等约 5–10 秒。
2. 手机/电脑连接开放热点 **`S3-Router-Setup`**。部分手机会提示“无互联网”，选择保持连接；如果提示无法上网，先暂时关闭移动数据再重试。
3. 浏览器打开 **`http://192.168.77.1`**（本项目没有 Captive Portal；若手机没有自动弹出登录页，请手动输入地址）。
4. 点击“扫描附近网络”，选一个 **2.4 GHz** 上游 Wi‑Fi（或手动输入名称）；填写上游密码，或勾选“上游为开放网络”。
5. 设置新的下游 Wi‑Fi 名称/密码（8–63 位可打印 ASCII）和管理员密码（8–64 位），点击“保存并进入路由模式”。
6. 设备重启后，开放热点消失。连接刚设置的下游 Wi‑Fi，打开 `http://192.168.77.1`，用刚设置的管理员密码登录。

手机热点默认常常是 5 GHz 或双频自动；请在上游设备上把热点切到 **2.4 GHz**，否则 ESP32‑S3 搜不到/连不上。更完整的操作见 [使用与刷机](docs/usage.md)。

### 4. 从源码编译

本项目在一个干净的 ESP-IDF **v6.1.1** 环境中完整编译通过：

```powershell
cd firmware
idf.py set-target esp32s3
idf.py build
idf.py -p COM5 flash monitor
```

也可以直接用官方 Docker 镜像：

```bash
docker run --rm -v "$PWD":/project -w /project/firmware espressif/idf:v6.1.1 idf.py build
```

没有安装 ESP-IDF？按 [Espressif 官方安装指南](https://docs.espressif.com/projects/esp-idf/en/latest/esp32s3/get-started/index.html) 安装 6.1.1；其他 IDF 版本未验证。推送和 PR 会自动运行 [构建工作流](.github/workflows/build.yml)。可调选项（国家码、默认 LAN 名称、配置热点名称、最大客户端数、备用 DNS）在 `idf.py menuconfig` → **S3 Budget Router** 中。

## 验证状态

| 检查 | 结果 |
| --- | --- |
| `idf.py set-target esp32s3 && idf.py build`（ESP-IDF 6.1.1 / Windows） | ✅ 成功；app 859,216 字节（约 0.82 MiB），3 MB factory 分区；本项目源码无编译警告 |
| 管理页 JavaScript 语法检查（Node 24） | ✅ 通过 |
| Playwright 无头浏览器 UI 冒烟测试（模拟 API）：配置模式、扫描、保存、登录、恢复出厂、移动端布局 | ✅ 通过；无页面错误/控制台错误；390 px 宽度无横向溢出 |
| 真实 ESP32‑S3 上板：射频连接、DHCP、NAPT、吞吐、功耗、长期稳定性 | ⚠️ **尚未验证**：构建环境没有连接 ESP32 硬件 |

因此，v1.0.0 的准确定位是 **“可复现编译 + 已做本地 UI 测试，等待首个真机验收”**。上板时请按 [测试与验收清单](docs/testing.md) 执行，尤其是上游关联、DNS 下发、NAPT 转发和实际吞吐。发现的问题欢迎提 Issue/PR。

界面预览（由本地模拟 API 在无头浏览器中渲染，不是实测数据）：

![管理页预览：运行状态与网络设置](docs/images/ui-dashboard.png)

## 文档

- [硬件与采购](docs/hardware.md)：BOM、板卡怎么选、供电、摆放、价格来源
- [刷机与使用](docs/usage.md)：合并镜像刷写、首次配置、修改设置、忘记密码、升级
- [设计说明](docs/design.md)：数据路径、NAPT/DHCP/DNS、状态机、API、安全边界
- [测试与验收](docs/testing.md)：已验证内容、未验证内容、真机验收步骤

## 目录结构

```text
.
├── firmware/                 ESP-IDF 工程（C + 内嵌 HTML/CSS/JS）
│   ├── main/
│   │   ├── main.c            启动：NVS → Wi-Fi → HTTP
│   │   ├── wifi_router.c/.h  APSTA、NAPT、DHCP/DNS、重连、状态
│   │   ├── web_server.c/.h   管理页与 JSON API
│   │   ├── router_config.c/.h 校验与 NVS 存取
│   │   ├── index.html        中文离线管理页
│   │   └── Kconfig.projbuild 可调选项
│   ├── partitions.csv        4 MB Flash 分区表
│   └── sdkconfig.defaults    NAPT、栈大小等默认配置
├── docs/                     硬件、使用、设计、测试与示意图
├── tests/                    可复现的模拟 API UI 冒烟测试
└── .github/workflows/        ESP-IDF CI 构建
```

## License

[MIT](LICENSE)。ESP-IDF 及其示例/文档分别遵循其各自许可证；本项目中的部分设计参考了 ESP-IDF `softap_sta` 示例的 NAPT 用法。

---

**English summary:** ESP32-S3 Budget Router turns a ~$5 ESP32-S3 mini board into a 2.4 GHz Wi-Fi-to-Wi-Fi IPv4 NAT router. It exposes an open setup AP only for first-run configuration, then a WPA2 LAN AP with DHCP, DNS hand-off, lwIP NAPT, reconnect with backoff, NVS-persisted settings, and an offline Chinese management UI. Build-verified with ESP-IDF 6.1.1 and UI-tested with a mocked API; hardware RF/throughput validation is still pending. See the docs above and the MIT license.
