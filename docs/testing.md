# 测试与验收

## 已验证的内容（构建机）

验证时间：**2026‑12‑17**；环境：Windows、ESP-IDF **v6.1.1**（`set-target esp32s3`）、Node.js **v24.22.3**、Playwright 无头模式（Microsoft Edge）。

### 1. 固件构建

```powershell
cd firmware
idf.py set-target esp32s3
idf.py build
```

- 结果：**成功（exit code 0）**。
- 本项目源码没有出现编译警告（`warning:` 计数为 0）。
- `esp32s3_budget_router.bin`：**859,216 字节**（约 0.82 MiB / 0.86 MB），小于 3 MB factory 分区，剩余约 2.18 MiB。
- 合并镜像：`esp32s3-budget-router-v1.0.0.bin`，**924,752 字节**；已用 `esptool image-info` 检查 ESP32‑S3 镜像头，并检查了偏移：`0x0` 为 bootloader、`0x8000` 为分区表、`0x10000` 为 app，NVS 区间 `0x9000–0xE000` 在合并镜像中为 `0xFF` 填充（因此全量刷合并镜像会清空配置）。
- 关键 sdkconfig 实际生效：`CONFIG_LWIP_IP_FORWARD=y`、`CONFIG_LWIP_IPV4_NAPT=y`、`CONFIG_LWIP_IPV6` 未启用、4 MB Flash、自定义分区表、`CONFIG_ROUTER_WIFI_COUNTRY="CN"`、`CONFIG_ROUTER_MAX_CLIENTS=8`。

构建输出与日志示例见构建机的 `dist/build-final.log`（不提交到仓库；可按上面命令复现）。

### 2. 前端语法

从 `firmware/main/index.html` 提取 `<script>` 后用 `node --check` 检查：**通过**（21,057 个字符的脚本，无语法错误）。

### 3. Playwright 模拟 API UI 冒烟测试

测试脚本：[tests/ui_mock_test.py](../tests/ui_mock_test.py)。它启动 Python 标准库写的模拟 API，加载真实的管理页 HTML，在无头浏览器中执行：

| 场景 | 结果 |
| --- | --- |
| 首次配置模式进入、热点提示、192.168.77.1 文案 | ✅ |
| 扫描并在 4 个含中文/引号/尖括号/长名称的网络中选开放/加密网络 | ✅ |
| 前端密码校验阻止空密码提交 | ✅ |
| 提交配置，校验 URL 编码表单（含中文 SSID） | ✅ |
| 重启遮罩、4 秒后出现重新加载按钮、自动用 sessionStorage 管理员密码进入已配置模式 | ✅ |
| 已配置状态下状态卡片（WAN IP、NAPT 等） | ✅ |
| 退出管理 → 错误密码提示 → 正确密码登录 | ✅ |
| 已配置状态扫描（带 `X-Admin-Password`）并选择网络 | ✅ |
| 恢复出厂确认 → 重启遮罩 → 重新进入首次配置模式 | ✅ |
| 390 px 宽度移动端截图、无横向溢出（overflow = 0 px） | ✅ |
| 页面异常 / console error | ✅ 均为 0 |

最终输出：

```text
setup view ok
scan names ['客厅 Wi-Fi', 'Coffee "Guest"', '邻居的<4G>', '弱信号网络_超长名称测试']
scan selection ok
posted {'wan_ssid': '客厅 Wi-Fi', 'wan_password': 'HomePass123', 'wan_open': '0', 'lan_ssid': 'S3-Studio', 'lan_password': 'RoutePass123', 'admin_password': 'AdminPass123'}
configured view ok
login ok
authenticated scan ok
reset -> setup ok
mobile horizontal overflow px: 0
ERRORS: []
UI SMOKE TEST PASSED
```

> 这是**浏览器 + 模拟 API** 的 UI 测试，不是固件集成测试：它不能证明 ESP32 上的 Wi‑Fi、DHCP、NAPT 能按预期工作。`docs/images/ui-dashboard.png` 是由该模拟测试截取的界面预览，页面中的 IP/信号等是模拟数据。

## 尚未验证的内容（真机待测）

构建机没有连接任何 ESP32‑S3 或串口设备，因此以下内容**均未在真实硬件上验证**：

- 固件下载/启动、实际时钟和堆内存；
- SoftAP 的实际广播、WPA2 关联、SoftAP 信道跟随 STA 信道；
- 上游 STA 关联（开放/WPA2/WPA3）、DHCP 租约、DNS 获取；
- 下游 DHCP/DNS 选项是否被手机/电脑正确采用；
- lwIP NAPT 的实际转发、重连后重新启用；
- 真实吞吐、延迟、功耗、发热、长期稳定性；
- 具体手机/电脑与上游路由器型号的兼容性；
- 首次配置后开放热点是否确实消失，以及重启后 NVS 配置的持久性。

在这些项目通过前，请把 v1.0.0 视为 **“可编译、UI 已冒烟验证、待真机验收”** 的版本。

## 真机验收清单

建议按顺序执行，并把结果记在 Issue/PR 或自己的笔记里。准备：一块 ESP32‑S3 板（4 MB Flash）、2.4 GHz 上游（手机热点或路由器）、电脑/手机客户端、可选的 `iperf3` 服务端（接在上游网络的另一台主机）。

### A. 启动与首次配置

- [ ] 刷入合并镜像（0x0），按 RESET；串口 115200 能看到 `FIRST RUN: open setup AP "S3-Router-Setup"` 或等价日志；没有反复重启。
- [ ] 手机/电脑能搜到并连接 `S3-Router-Setup`（开放）；连接后从 DHCP 得到 `192.168.77.x`、网关 `192.168.77.1`；DNS 应为 `223.5.5.5`（首次、尚无 WAN 时的备用 DNS）或你配置的 `ROUTER_FALLBACK_DNS`。
- [ ] 浏览器打开 `http://192.168.77.1` 能看到管理页（非 HTTPS）。若手机称“无互联网”，选保持连接/暂时关闭移动数据后可打开。
- [ ] 点击“扫描附近网络”能列出附近 2.4 GHz SSID；选一个加密网络会取消勾选“上游为开放网络”；选标注开放的会勾选。
- [ ] 填错/漏填密码时页面阻止提交；用正确信息保存，页面出现重启遮罩。
- [ ] 5–10 秒后 `S3-Router-Setup` 消失，出现新的下游 SSID；旧开放热点不可再连。
- [ ] 新下游 Wi‑Fi 需要密码（WPA2）；连接后客户端拿到新网段 `192.168.77.x`、网关 `192.168.77.1`。
- [ ] 打开管理页要求管理员密码；错误密码无法查看完整状态/扫描/保存；正确密码可登录。
- [ ] 未登录时请求 `http://192.168.77.1/api/status` 只返回 `auth_required:true` 摘要；未带正确 `X-Admin-Password` 请求 `/api/scan` 或 POST `/api/config` 返回 401。

### B. WAN、DNS、NAPT

- [ ] 登录后状态页显示“上游已连接，正在转发”；上游 IP 来自上游 DHCP（不是 192.168.77.x）、显示网关/DNS/信号/信道；NAPT 显示已启用。
- [ ] 从下游客户端 `ping 192.168.77.1` 通；`ping <上游网关>` 通；域名解析正常（`nslookup example.com`）。
- [ ] 下游客户端的 DNS 服务器与状态页“下游 DNS”一致（或稍后续租后一致）。如果上游 DHCP 没给 DNS，确认使用备用 DNS 且域名仍可解析。
- [ ] 从下游客户端访问 HTTP/HTTPS 网站正常；大文件下载能开始并完成。
- [ ] `iperf3` 实测（上游侧主机运行 `iperf3 -s`，下游客户端 `iperf3 -c <上游侧主机IP> -t 20 -P 1`，再试 `-P 4`）：记录方向、吞吐、延迟/抖动。**结果仅记录，本仓库没有预设达标阈值**；单射频 2.4 GHz 的数值会明显低于纯 STA/纯 AP 指标。
- [ ] 连续运行 10 分钟以上，无反复断开/重启。

### C. 断线、重连和边界行为

- [ ] 关闭上游热点/路由器：管理页变为“正在连接”，NAPT 显示未启用；LAN 管理页仍能打开。
- [ ] 重新开启上游：**无需重启 ESP32**，最长约 30 秒内自动重新关联、拿到租约、NAPT 恢复，客户端可继续上网。
- [ ] 重启 ESP32（拔插电源）：已保存的下游 SSID/密码、上游设置、管理员密码仍在；不需要重新配置。
- [ ] 连续断电重启 5–10 次，热点与配置仍稳定。
- [ ] 修改测试：把下游 Wi‑Fi 密码留空保存 → 旧密码仍可连接；改一个新管理员密码保存 → 用新密码登录，旧密码失败；把上游设为开放网络再切回加密网络（不填密码应被拒绝，填密码可保存）。
- [ ] 上游/下游同名或空密码等异常输入被拒绝，且不会导致设备死机。
- [ ] 超过最大客户端数（默认 8）时，新客户端无法关联；减少负载后新客户端可再次关联。
- [ ] 如果愿意，制造 `192.168.77.0/24` 上游冲突：串口应出现“subnet overlaps”错误日志；确认不会误以为能正常路由（需修改上游 LAN 网段）。

### D. 重置、升级与恢复

- [ ] 登录后“恢复出厂设置”→ 确认 → 设备重启为 `S3-Router-Setup` 开放热点，原下游 SSID 不再广播，旧管理员密码无管理权限。
- [ ] 再次完成首次配置，确认可以反复配置。
- [ ] 忘记管理员密码场景：用 esptool `erase-region 0x9000 0x5000`（或 v4 `erase_region`）擦 NVS → RESET → 进入首次配置模式。
- [ ] 仅 app 升级：刷 `…-app.bin` 到 `0x10000` → 原配置仍保留（分区未变的前提下）。
- [ ] 全量合并镜像重刷 → 配置被清空，进入首次配置模式。

### E. 稳定性和记录

- [ ] 24 小时持续运行：记录是否掉线（及恢复时间）、板卡温度、供电规格、实际同时在线客户端数；可用串口或定期 `/api/status` 记录 RSSI/信道/可用堆。
- [ ] 至少用 2 台不同系统的客户端（如 Android + Windows，或 iOS + macOS）完成 DHCP、DNS、网页访问。
- [ ] 若某一步失败：记录开发板型号/芯片丝印、上游设备型号与信道、客户端系统、串口日志（不要把真实 Wi‑Fi 密码或管理员密码贴出来）、复现步骤，提交 Issue。

## 高风险点提示

首次真机验证请优先检查：

1. **AP+STA 共存下上游能否关联成功**（`wifi_router_start()` 的启动顺序、`esp_wifi_set_country_code()` 调用时机）。
2. **NAPT 是否真正生效**（`esp_netif_napt_enable()` / 默认出口 / IP forward）。
3. **DNS 选项是否正确下发**（上游 DHCP → AP DHCP option 6；客户端续租即可）。
4. **切换开放/加密上游时密码语义**、首次配置后开放热点是否关闭。
5. **静态 DHCP/DNS 初始化与重启**：当前实现已尽早设置备用 DNS，但仍需真实客户端验证。

如果真机测试发现 bug，这些通常集中在 `firmware/main/wifi_router.c` 的初始化/事件处理，而不是构建配置。
