# 设计说明

## 目标与非目标

**目标**：只用一块 ESP32‑S3 开发板，把现有 2.4 GHz Wi‑Fi 变成一个有独立下游 SSID、WPA2、DHCP、DNS 下发、IPv4 NAT、网页管理和自动重连的小路由器；BOM 尽量接近零。

**非目标**：千兆/5 GHz 路由、OpenWrt 级可编程性、多 WAN、PPPoE、IPv6、VPN、广告过滤、企业级安全、长期高负载稳定性承诺。

架构与数据路径图见 [architecture.svg](images/architecture.svg)。

## 为什么是“APSTA + lwIP NAPT”

ESP32‑S3 只有一颗 2.4 GHz Wi‑Fi 射频（802.11 b/g/n，Wi‑Fi 4），没有额外的以太网 MAC。要让下游设备经 ESP32‑S3 访问上游网络，可选方案包括：

- **二层桥接/嗅探转发**：只把帧在 STA 和 SoftAP 之间搬运，仍然需要上游 DHCP 给下游客户端分配地址；通常不能被普通上游路由器接受，而且无法隐藏下游客户端。本项目的 `softap_sta` 示例演示了**三层 NAT 路由**的可行性。
- **SoftAP + STA + lwIP NAPT（本方案）**：ESP32‑S3 自己作为上游的 DHCP 客户端，同时给下游当 DHCP 服务器；开启 AP 与 STA 共存，默认出口设为 STA，在 AP netif 上开启 `esp_netif_napt_enable()`。下游设备只需把本机当普通 IPv4 网关即可。
- **外接有线 WAN 网卡**：增加器件和成本，且 W5500 等 SPI 网卡吞吐/CPU 占用也不小；不符合“极低成本”的首要目标。

本方案沿用 ESP-IDF 官方 `softap_sta` 示例的 NAPT 用法，并在其之上补充配置存储、网页、首次配置 AP、DNS 兜底、断线重连与状态展示。

## 网络与地址规划

| 项目 | 值 / 行为 |
| --- | --- |
| 下游 SoftAP 网关 | **192.168.77.1 / 24**（固定；ESP-IDF 的 AP netif 上自定义 IP） |
| 下游 DHCP | ESP-IDF/lwIP 内置 DHCP 服务器，向关联的 LAN 客户端分配 `192.168.77.x` 地址；默认池范围使用 IDF 默认行为，本项目未在 UI 暴露修改 |
| 下游 DNS | DHCP option 6 下发给 LAN 客户端；上游拿不到 DNS 时使用编译期备用 DNS（默认 `223.5.5.5`） |
| 下游安全 | WPA2‑PSK；密码 8–63 位可打印 ASCII；首次配置阶段除外（开放 AP） |
| 上游连接 | STA 模式，DHCP 客户端；只关联 2.4 GHz；支持开放/WPA2/WPA3‑Personal（由 ESP-IDF STA 决定，不支持 WPA2‑Enterprise）；不支持 WEP |
| 上游 WAN 地址 | 由上游 DHCP 分配；若上游使用 `192.168.77.0/24`，会和 LAN 网段冲突（固件日志会报错提醒） |
| 地址族 | IPv4 only；`CONFIG_LWIP_IPV6=n` |
| 最大客户端数 | 默认 8，`ROUTER_MAX_CLIENTS` 可设 1–10 |

> 在 APSTA 模式下，ESP‑IDF 规定 STA 所在上游信道优先于 SoftAP 配置的信道；STA 连接/切换信道时，SoftAP 会跟随（使用 CSA 通知已关联客户端）。因此 `wifi_ap_config.ap.channel = 1` 只是初始值，状态页显示的是实际信道。

## 启动与运行流程

### 启动顺序

1. `nvs_flash_init()`（空片、无空闲页或新版本时先擦除）。
2. `esp_netif_init()` + 创建默认事件循环。
3. `router_config_load()`：从 NVS 读入配置；缺失或校验失败则使用默认值，`configured = false`。
4. `wifi_router_start()`：
   - 创建默认 Wi‑Fi AP / STA netif；
   - 把 AP netif 设为 `192.168.77.1/24`，启动 AP DHCP 服务器，并把备用 DNS 预先写入 DHCP DNS 选项；
   - 初始化 Wi‑Fi（配置存 RAM，不依赖 WiFi 驱动自己的 NVS 存储）；
   - 设置国家码/工作模式 `WIFI_MODE_APSTA`；
   - 若已配置：SoftAP 使用保存的下游 SSID + WPA2 密码，并设置 STA 的上游 SSID/密码；若未配置：SoftAP 为开放热点 `S3-Router-Setup`，不主动连接上游；
   - 启动 Wi‑Fi、设置国家码（失败则记录警告）、关闭 Wi‑Fi 省电（`WIFI_PS_NONE`，换更稳的延迟）。
5. `web_server_start()`：在 port 80 启动 HTTP 服务并注册路由。

### 首次配置模式（`configured == false`）

- SoftAP：SSID 为 `ROUTER_SETUP_SSID`（默认 `S3-Router-Setup`），**开放认证**。
- 不调用 `esp_wifi_connect()`，WAN 状态为 `disabled`。
- 管理 API 不要求管理员密码（还没有管理员密码）。这是有意的便利性 trade-off，也意味着**第一次配置应尽快完成，不要在公共场合长期停留在该模式**。
- 保存配置 → 写 NVS → 发送响应 → 约 1.2 秒后 `esp_restart()`。重启后进入已配置模式，开放热点消失。

### 已配置模式（`configured == true`）

- SoftAP：保存的下游 SSID，WPA2‑PSK + PMF capable；管理 API 需要管理员密码。
- STA 状态机：
  - 启动后 `WIFI_EVENT_STA_START` → `CONNECTING` → `esp_wifi_connect()`。
  - 关联成功（`SAE`/WPA2 协商由驱动处理）→ 等待 IPv4 租约。
  - `IP_EVENT_STA_GOT_IP` → 记录 IP/掩码/网关；读取上游 DNS；把它（或备用 DNS）写入 AP DHCP 的 DNS；设 STA 为默认出口；在 AP netif 上启用 NAPT；状态变 `CONNECTED`。
  - `WIFI_EVENT_STA_DISCONNECTED` → 关闭 NAPT、清空租约状态、进入 `CONNECTING`，按 1、2、4、8、16、30、30… 秒退避重连（成功拿到 IP 后重置计数）。
  - `IP_EVENT_STA_LOST_IP` → 关闭 NAPT/清空租约，等待重新获取。
- 管理页面仍可在没有上游时打开：LAN 和本机管理页不依赖上游；只是 WAN 状态显示“正在连接”。

### 首次失败/边界保护

- 启动时所选国家码被驱动拒绝：记日志并使用驱动默认（`01` 世界安全模式）。
- 上游 DHCP 不下发 DNS：使用 `ROUTER_FALLBACK_DNS`；如果备用 DNS 也无法解析（配置为空/非法），记录“No usable DNS server”并继续（IP 仍可通，域名可能无法解析）。
- 上游与下游网段相同：拿到租约时记录错误日志，但不会自动重新编址（需要用户改上游 LAN 网段）。

## 数据路径与 lwIP 配置

```
LAN 客户端
  │  (802.11, WPA2)
  ▼
SoftAP netif (192.168.77.1/24)
  │  IPv4 forward, lwIP NAPT
  ▼
STA netif (上游 DHCP 地址)
  │  (802.11 STA, 2.4 GHz)
  ▼
上游 AP / 路由器 → Internet
```

关键配置与调用：

- `sdkconfig.defaults`：`CONFIG_LWIP_IP_FORWARD=y`、`CONFIG_LWIP_IPV4_NAPT=y`、`CONFIG_LWIP_IPV6=n`。
- 在 `IP_EVENT_STA_GOT_IP` 之后：
  1. `esp_netif_get_dns_info(sta, ESP_NETIF_DNS_MAIN, ...)` 取出上游主 DNS；
  2. 如为空/0.0.0.0，改用 `ROUTER_FALLBACK_DNS`；
  3. 停止 AP DHCP 服务器 → `esp_netif_dhcps_option(... ESP_NETIF_DOMAIN_NAME_SERVER ...)` 打开 DNS option → `esp_netif_set_dns_info(ap, ESP_NETIF_DNS_MAIN, ...)` → 重启 AP DHCP 服务器；
  4. `esp_netif_set_default_netif(sta_netif)`；
  5. `esp_netif_napt_enable(ap_netif)`。
- 注意顺序：先用备用 DNS 初始化 AP DHCP，再在 WAN 获得租约时改为上游 DNS。这样，即使 LAN 客户端在上游关联完成前就拿了 DHCP 租约，也不会只拿到空 DNS；它们使用备用公网 DNS 仍能在 WAN 起来后解析（或在续租后使用上游 DNS）。
- `esp_netif_napt_enable()` 只应在 AP netif 上启用；断开上游时调用 `esp_netif_napt_disable()`。`esp_netif_set_default_netif(sta_netif)` 确保上游出口选择。
- **没有自写 DNS 代理/缓存服务器**：DNS 由下游客户端直接发往 DHCP 下发的上游 DNS 或备用 DNS，经 NAPT 转发。也没有 captive portal 的 DNS 劫持。

### NAPT 不支持/未暴露的内容

- 没有手动端口映射/端口转发 UI、DMZ、UPnP、NAT-PMP。
- 没有自定义路由表、策略路由、防火墙规则或 QoS。
- 没有 IPv6 地址分配与转发。

## 配置与 NVS

- 命名空间：`router`；键：`cfg`；值为固定长度的配置 blob（magic `0x53335254`、版本 1）。
- 被持久化的字段：`wan_ssid`、`wan_password`、`lan_ssid`、`lan_password`、`admin_password`。运行时的 `configured` 不在 blob 内。
- 全部字符串限长并在 load 时校验；NVS 数据缺失、版本不符、magic 不符、字段不合法时：**不崩溃**，使用默认值并进入首次配置模式。
- `nvs_set_blob` 后 `nvs_commit`；保存后立即重启。配置区位于 `0x9000`（20 KB），远大于 267 字节的 blob。
- 校验规则：
  - SSID：1–32 **字节**，不能含 C0 控制字符或 DEL（UTF‑8 文本允许，一个汉字通常 3 字节）；
  - WPA 密码：8–63 字节，仅可打印 ASCII（0x20–0x7e）；上游密码允许空（开放网络）；
  - 管理员密码：8–64 字节，仅可打印 ASCII；
  - 配置热点 SSID 来自 Kconfig；已保存的下游配置字段必须全部通过校验。
- 记住的密码以明文存于 NVS 和 RAM；没有做 Flash 加密或安全启动。

## HTTP 管理页与 API

管理页 HTML/CSS/JS 作为单文件内嵌在固件里（`EMBED_TXTFILES`），不加载外部字体/脚本；无 CDN 依赖。界面使用 DOM `textContent` 渲染扫描结果，不把 SSID 拼进 HTML。

| 方法 | 路径 | 鉴权 | 作用 |
| --- | --- | --- | --- |
| GET | `/` | 否 | 管理页 |
| GET | `/favicon.ico` | 否 | 204 空响应（减少 404 噪声） |
| GET | `/api/status` | 已配置时：否（只返回摘要）；查看完整状态时：需要 | 首次模式直接返回完整状态；已配置模式未鉴权返回 `auth_required:true` 与版本；鉴权成功后返回 WAN/LAN/配置/内存/运行时间 |
| GET | `/api/scan` | 是（首次模式自动放行） | 阻塞扫描附近 2.4 GHz 网络，按信号排序、SSID 去重，最多 20 条 |
| POST | `/api/config` | 是（首次模式自动放行） | 校验并保存全部设置；成功后约 1.2 秒重启 |
| POST | `/api/reset` | 是（首次模式自动放行） | 清除 NVS 配置；约 1 秒后重启回开放配置热点 |

鉴权：请求头 `X-Admin-Password` 的值为管理员密码的 URL 编码形式（JS 用 `encodeURIComponent`，服务端按 URL 解码）。服务端做常量时间比较；在首次配置模式下（`configured == false`）全部 API 自动放行。未授权 API 返回 `401` JSON。

`POST /api/config` 的正文为 `application/x-www-form-urlencoded`：

| 字段 | 说明 |
| --- | --- |
| `wan_ssid` | 必填，1–32 字节 |
| `wan_password` | 上游密码；已配置模式下留空表示保持原密码；首次配置/原为开放网络时必须填或勾选 `wan_open` |
| `wan_open` | `1` 表示上游开放网络（清空上游密码） |
| `lan_ssid` | 必填，1–32 字节 |
| `lan_password` | 已配置模式下留空表示保持原密码；首次配置必须填 |
| `admin_password` | 已配置模式下留空表示保持原密码；首次配置必须填 |

成功响应形如 `{"ok":true,"message":"设置已保存，设备正在重启","rebooting":true}`。错误响应统一为 `{"ok":false,"error":"...","message":"..."}`，常见 `error`：`auth_required`、`invalid_config`、`scan_failed`、`save_failed`。请求体上限 1023 字节，超限返回 413。

网页侧：

- 不在 localStorage 持久化管理员密码；只在当前标签页的 `sessionStorage` 保存，登录/配置成功后更新；退出管理或新开标签页需重新输入。
- 首次配置模式：显示开放热点提示、预填下游 SSID，管理密码/下游密码必填；扫描结果点击后会填入 WAN 的 SSID；若所选网络标注为开放，会自动勾选“开放网络”。
- 已配置模式：密码输入框留空表示保持不变；如果当前 WAN 是开放网络，必须勾选开放网络或输入新密码，服务端会拒绝“未选开放但密码为空”的配置。
- 页面每 8 秒在可见且空闲时刷新 `/api/status`；自动刷新只更新状态卡片，不重填表单。
- 状态 JSON 的字段：`version`、`setup_mode`、`auth_required`、`uptime_s`、`heap_free`、`wan{state,ssid,ip,netmask,gateway,dns,rssi,channel}`、`lan{ssid,ip,channel,clients,max_clients,napt}`、`config{wan_ssid,lan_ssid,wan_open}`、`setup_ap_ssid`。`wan.state` 取值 `disabled` / `connecting` / `connected`。

HTTP 服务设置：端口 80、任务栈 8192、最大 4 个 socket、LRU purge 开启、最多 8 个 URI handler；HTML 响应带 CSP（`default-src 'self'; style-src 'unsafe-inline'; script-src 'unsafe-inline'; ...`）、`X-Content-Type-Options: nosniff`、`Referrer-Policy: no-referrer`、`X-Frame-Options: DENY`。

## 可调参数与资源

- 主要 Kconfig 选项见 [使用与刷机](usage.md#可调编译选项) 和 `firmware/main/Kconfig.projbuild`。
- `sdkconfig.defaults`：主任务栈 4096、事件任务栈 4096、`LWIP_MAX_SOCKETS=16`、HTTPD 请求头上限 1024、URI 上限 512、`-O2` 性能优化、4 MB Flash、自定义分区表。
- 固件 Flash 布局：
  - bootloader 位于 0x0（ESP32‑S3）；
  - 分区表位于 0x8000；
  - `nvs` 0x9000，大小 0x5000；
  - `phy_init` 0xe000，大小 0x1000；
  - `factory` app 0x10000，大小 **0x300000（3 MB）**；
  - 没有 OTA 分区。
- 当前 app 为 859,216 字节（约 0.82 MiB，见 [测试与验收](testing.md)），空间余量充足，但**不支持 OTA**；升级通过 USB 重新刷写。
- 运行时任务：ESP‑IDF 事件循环任务、Wi‑Fi/lwIP 任务、`esp_timer` 任务（重连）、HTTP 服务器任务。没有自建长生命周期线程；扫描在 HTTP 任务里阻塞执行。

## 安全模型与已知限制

这是一个面向受信任本地环境的极简路由器，不是经安全审计的产品。

1. **首次配置开放 AP 无密码，API 无鉴权**。配置完成后开放 AP 自动消失；不要在未完成配置时把它放到不可信环境，配置后也请确认 `modeBadge` 不再显示“首次配置”。
2. **管理页是纯 HTTP**，管理员密码通过自定义请求头在 LAN 内以明文传输（Wi‑Fi 空口由 WPA2 保护，但 LAN 上可被 ARP 欺骗等方式截获）；不要通过端口映射把 80 端口暴露到公网。本项目没有 HTTPS/TLS 管理页，也没有防暴力破解限速。
3. **密码明文存 NVS**，未启用 Flash 加密；能物理接触板子并读出 Flash 的人可以读取配置。管理员密码错误无法找回，只能擦除配置。
4. **NAPT 不是 LAN 侧防火墙**：它只转换 IPv4 地址/端口；没有 ACK 扫描、连接限制、SYN flood 防护、客户端隔离或按客户端的过滤。下游客户端彼此可访问，也能访问管理页（仍受管理员密码保护）。
5. **仅 WPA2‑PSK 的下游 AP**（无 WPA3/OWE/802.1X）；上游 STA 支持受 ESP‑IDF 支持的开放/WPA2/WPA3‑Personal，不支持企业认证。
6. **没有 OTA 签名校验/安全启动**；刷机口和 USB 是天然的信任边界。能从 USB 刷写的人可以改固件。
7. **国家码**默认 `CN`，在别的国家使用前请修改为当地代码；Wi‑Fi 法规合规由使用者负责。
8. **性能不是安全或可用性保证**：单射频共享、无 QoS、无连接数保障；高负载时 DHCP/管理页也可能变慢。

## 为什么没有这些常见功能

- **OTA**：需要 A/B OTA 分区与签名/回滚策略；会把 3 MB 的单分区切成两个更小的槽，增加复杂度且当前固件本身 <1 MB。需求是“极低成本”，USB 刷写已经足够。
- **Captive Portal**：要额外做 DNS 劫持/HTTP 重定向，且各手机系统的门户探测 URL 经常变化；本项目管理地址固定且页面内已有清晰指引。手机若自动切回移动数据，临时关掉移动数据即可。
- **自定义 DNS 服务器/代理**：不增加成本，但增加一个可能失效的组件；直接下发上游/备用 DNS 更简单。
- **UI 改 LAN 网关/DHCP 池**：会牵涉重启 AP、切换 IP 时丢失管理连接及多网段校验；当前固定 `192.168.77.1/24` 在低成本场景足够。需要时改代码或用 Kconfig/宏扩展即可。
- **动态选择空闲信道/自动信道**：单射频必须跟随上游信道；没有余力另开协调信道。

## 后续可做

- 真机吞吐/稳定性数据与不同板卡/上游路由器的兼容性矩阵；
- 可选的 Captive Portal、W5500 有线 WAN、状态 LED（不同板卡 LED 引脚不同，暂未实现）、OTA/双分区与签名；
- 可选运行期 LAN 网关/网段设置与自动冲突处理；
- 更严格的 HTTP 会话认证、限速与 HTTPS（需要额外的 TLS 资源与证书方案）。
