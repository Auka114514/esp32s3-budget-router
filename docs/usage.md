# 刷机与使用

## 1. 下载与校验

在 [Releases](https://github.com/Auka114514/esp32s3-budget-router/releases/latest) 下载：

- `esp32s3-budget-router-v1.0.0.bin`：**合并镜像**（bootloader + 分区表 + app），从地址 `0x0` 刷入。第一次刷机用这个。
- `esp32s3-budget-router-v1.0.0-app.bin`：仅 app，从地址 `0x10000` 刷入。以后升级用这个，不会覆盖 NVS 里的 Wi‑Fi 配置。
- `SHA256SUMS.txt`：上述文件的 SHA‑256。

Windows PowerShell 校验：

```powershell
Get-FileHash .\esp32s3-budget-router-v1.0.0.bin -Algorithm SHA256
```

Linux/macOS：

```bash
sha256sum -c SHA256SUMS.txt
```

## 2. 刷入固件

### 准备

- ESP32‑S3 开发板、**可传数据的 USB‑C 线**、电脑；
- Python 3 + esptool（如果已装 ESP-IDF，直接在 ESP-IDF 环境里使用即可）。esptool v5 的模块调用写作 `python -m esptool`；较旧的 v4 写作 `esptool.py`，且用下划线式命令名。

查看串口：

- Windows：设备管理器 → 端口（COM 和 LPT），例如 `COM5`；或运行 `mode` 查看。
- Linux：通常是 `/dev/ttyACM0`（原生 USB）或 `/dev/ttyUSB0`（USB 转串口桥）。
- macOS：`/dev/cu.usbmodem...` 或 `/dev/cu.usbserial-...`。

Linux 普通用户访问串口需要把自己加入 `dialout` 组（然后注销重登）：

```bash
sudo usermod -aG dialout "$USER"
```

### 写入合并镜像（ESP-IDF 6.x / esptool v5）

```powershell
python -m esptool --chip esp32s3 --port COM5 --baud 460800 write-flash 0x0 esp32s3-budget-router-v1.0.0.bin
```

### 写入合并镜像（esptool v4）

```powershell
esptool.py --chip esp32s3 --port COM5 --baud 460800 write_flash 0x0 esp32s3-budget-router-v1.0.0.bin
```

Linux/macOS 把 `COM5` 换成对应设备名。`--baud 460800` 是偏保守的速率；如果线材好，可以试 921600，失败就降回 115200/460800。部分原生 USB 板卡可加 `--before usb-reset`（v5），但不是必需。

### 进不了下载模式？

1. 确认数据线能传数据（不是仅充电线），换一个 USB 口；
2. 按住 **BOOT** 键；
3. 点按一下 **RESET/EN** 键；
4. 松开 BOOT，再次运行刷写命令；
5. 刷完后按一下 RESET 启动。

有些板把按键标成 `IO0`/`BOOT`、`EN`/`RST`。如果同时有 `USB` 和 `UART` 两个 Type‑C 口，可换另一个口再试；某些带 UART 桥的板子需要安装对应桥接芯片驱动。

刷写完成后，合并镜像会覆盖包括 NVS 在内的前段 Flash，所以**原有配置会被清空**并进入首次配置模式。只想保留配置地升级固件时，请使用“仅 app”：

```powershell
python -m esptool --chip esp32s3 --port COM5 --baud 460800 write-flash 0x10000 esp32s3-budget-router-v1.0.0-app.bin
```

> 仅 app 升级的前提是分区表没有变化；如果以后的版本改变了 `partitions.csv` 或 NVS 数据格式，请阅读对应 Release Note，必要时重新刷合并镜像并重新配置。

## 3. 首次配置（开放热点模式）

1. 把板子接到 5V/≥1A 的 USB 电源，等 5–10 秒。
2. 在手机或电脑的 Wi‑Fi 列表里找到并连接 **`S3-Router-Setup`**（开放、无密码）。
3. 部分系统会提示“此网络无法访问互联网，是否保持连接？”——选择**保持连接**。如果它反复切回移动数据，可暂时关闭移动数据。
4. 浏览器打开 **<http://192.168.77.1>**。
   - 本项目没有实现 Captive Portal，不会自动弹出登录页；请手动输入地址，且使用 `http://` 而不是 `https://`。
   - 如果用了 VPN、代理或强制门户，请先关闭。
5. 在“首次配置”页面：
   - **上游 Wi‑Fi（WAN）**：点“扫描附近网络”，选一个 2.4 GHz 网络；或手动填 SSID。只有上游是开放网络时才勾选“上游为开放网络（无密码）”。
   - **下游 Wi‑Fi（LAN）**：默认名称 `S3-Router`，可以改。密码 8–63 位可打印 ASCII 字符。
   - **管理密码**：8–64 位可打印 ASCII 字符，用于登录 `192.168.77.1` 的管理页。
6. 点“保存并进入路由模式”。页面会显示重启提示。
7. 等 5–10 秒。**`S3-Router-Setup` 会消失**，取而代之的是你设置的下游 Wi‑Fi（例如 `S3-Router`，WPA2 加密）。
8. 手机/电脑连接新的下游 Wi‑Fi，再打开 **<http://192.168.77.1>**，用刚设置的管理员密码登录。
9. 正常情况下，首页会显示“**上游已连接，正在转发**”和“已联网”。下游设备此时应能上网。

### 首次配置常见卡点

| 现象 | 处理 |
| --- | --- |
| 搜不到 `S3-Router-Setup` | 等 10 秒；确认供电够、板子不是不断重启；确认刷的是本固件的合并镜像。可接串口看启动日志（见第 8 节）。 |
| 搜到但打不开 `192.168.77.1` | 确认连接的是该热点；关闭移动数据/VPN；手动输入完整的 `http://192.168.77.1`；允许系统“保持无互联网连接”。 |
| 扫描不到上游 Wi‑Fi | ESP32‑S3 只支持 **2.4 GHz**。把手机热点/路由器改为 2.4 GHz 或双频合一；离远一点的 5 GHz 网络本来就不会出现在列表里。 |
| 保存后找不到新的下游 Wi‑Fi | 等 10 秒；确认记下的 SSID 没有拼错；按 RESET 再试；如果管理密码忘掉，见第 6 节。 |
| 连上下游 Wi‑Fi 但无法上网 | 先看管理页首页：是“正在连接上游”还是“上游已连接，正在转发”。前者检查上游 SSID、密码、2.4 GHz 和信号；后者检查 DNS、上游是否限制接入设备，以及上游网段是否与本机 `192.168.77.0/24` 冲突。 |

## 4. 日常使用与状态页

管理页（<http://192.168.77.1>）的首页会显示：

- **上游 IP（WAN）**、网关、下游 DNS。下游 DNS 优先采用上游 DHCP 下发的 DNS；上游没有给 DNS 时使用“备用 DNS”选项（默认 `223.5.5.5`）。
- 上游信号（dBm）、上游当前信道、下游 SoftAP 当前信道。
- 下游客户端数 / 最大客户端数（默认上限 8）。
- NAT 转发状态：只有拿到上游 IP 后才会显示“已启用”。
- 运行时间、可用堆内存、固件版本。

页面每 8 秒自动刷新一次状态（仅当页面在前台时）；也可以点“刷新状态”。刷新只更新状态卡片，不会覆盖你正在填写的表单。

**扫描上游会让单射频短暂离开当前信道，可能让正在上网的设备卡一下**。不要在进行大文件传输、通话或游戏时点扫描。

## 5. 修改设置

1. 连接下游 Wi‑Fi，打开 `http://192.168.77.1`，用管理员密码登录。
2. 修改需要改的项：
   - 上游 SSID 可点“扫描附近网络”重选，或手动输入；Wi‑Fi 密码留空 = **保持现有密码**。
   - 若上游是没有密码的开放网络，勾选“上游为开放网络”。从开放网络切换到加密网络时，必须填写新密码（留空不会自动变成“沿用空密码”）。
   - 下游 Wi‑Fi 名称默认预填当前值；下游密码留空 = 保持现有密码。
   - 管理员密码留空 = 保持现有密码。修改后，浏览器会把新密码保存在当前标签页的 sessionStorage 中，并在重启后尝试用它重新登录。
3. 点“保存并重启”。设备会断开几秒并重启。
4. 若改了**下游 Wi‑Fi 名称或密码**，需要先在设备上连接新的 Wi‑Fi；若没改，稍等后点页面的“重新加载”或用原 SSID 重新打开管理页。用新的/原管理员密码登录。

每次保存都会重启，配置在重启后从 NVS 读回。管理员密码错误或缺失时，API 会返回 401；普通家庭成员连接下游 Wi‑Fi 不需要知道管理员密码。

## 6. 恢复出厂 / 忘记管理员密码

### 记得管理员密码

登录管理页 →“恢复出厂设置”→ 确认。设备重启后回到开放热点 `S3-Router-Setup`，所有上游/下游 Wi‑Fi 及管理员密码被清空。之后按照第 3 节重新配置。

### 忘记管理员密码

管理页没有后门；通过串口/下载口物理清除配置。两种方式任选：

**A. 只擦 NVS 配置区（保留固件）**，ESP-IDF 6.x 的 esptool v5：

```powershell
python -m esptool --chip esp32s3 --port COM5 erase-region 0x9000 0x5000
```

esptool v4 的命令是 `erase_region 0x9000 0x5000`。擦完按一下 RESET，设备会回到首次配置模式。`0x9000` 和 `0x5000` 来自本项目的 `partitions.csv`；如果你自己改过分区表，请以实际 NVS 偏移/大小为准。

**B. 重新刷合并镜像**：按第 2 节从 `0x0` 刷 `esp32s3-budget-router-v1.0.0.bin`。这会连同固件一起重置，配置也会清空。

## 7. 从源码升级 / 编译

```powershell
cd firmware
idf.py set-target esp32s3
idf.py build
```

编译产物在 `build/`：

- `build/esp32s3_budget_router.bin`：仅 app；刷到 `0x10000`；
- `build/bootloader/bootloader.bin`：刷到 `0x0`；
- `build/partition_table/partition-table.bin`：刷到 `0x8000`；
- `idf.py merge-bin -o esp32s3-budget-router.bin` 可生成合并镜像（先编译；命令在 `build/` 内执行，输出位于 `build/esp32s3-budget-router.bin`）。

常规 `idf.py -p COM5 flash` 会分别刷 bootloader、分区表和 app，通常保留 NVS 配置；`idf.py erase-flash` 或合并镜像会清空配置。改分区表时请自行保留 NVS 或重新配置。

### 可调编译选项

`idf.py menuconfig` → **S3 Budget Router**：

| 选项 | 默认 | 说明 |
| --- | --- | --- |
| `ROUTER_WIFI_COUNTRY` | `CN` | Wi‑Fi 监管国家码；在其他国家使用请改成当地 ISO 代码（如 `US`、`DE`、`JP`），否则信道/功率规则可能不合规。 |
| `ROUTER_DEFAULT_LAN_SSID` | `S3-Router` | 首次表单里预填的下游 SSID（不是已保存配置）。 |
| `ROUTER_SETUP_SSID` | `S3-Router-Setup` | 首次配置开放热点名称。修改后需重新编译并刷机；页面上的热点名称/后续提示会通过状态接口动态显示，但“连接失败”页的提示仍写着默认值。 |
| `ROUTER_MAX_CLIENTS` | `8` | SoftAP 最大关联客户端数（1–10）。单射频下越多越容易互相拖慢。 |
| `ROUTER_FALLBACK_DNS` | `223.5.5.5` | 上游 DHCP 未提供 DNS 时下发给客户端的 IPv4 DNS。可改成 `1.1.1.1`、`9.9.9.9` 或本地解析器。 |

> 下游网关固定为 `192.168.77.1`，没有做成运行时配置项。修改 `ROUTER_SETUP_SSID` 后，如果首次配置页面打不开，请以串口日志里的 `FIRST RUN: open setup AP "..."` 和实际扫描结果为准。

## 8. 串口日志与排查

从源码构建并连接串口后运行：

```powershell
idf.py -p COM5 monitor
```

退出监视器按 `Ctrl+]`。默认日志级别为 INFO。正常启动日志会包含 `FIRST RUN: open setup AP "S3-Router-Setup"; browse to http://192.168.77.1` 或 `LAN AP: ... WPA2-PSK, 192.168.77.1/24`；获取到上游租约后会出现 `WAN connected`、`NAPT enabled on the LAN interface`。

- 板子只有原生 USB 口（SuperMini / S3‑Zero 常见）时，USB‑Serial‑JTAG 是次级控制台；请在电脑上选择该原生 USB 枚举出的端口。
- 如果 `idf.py monitor` 里一直空白，确认 serially 选择正确端口，或在 `idf.py menuconfig` → **Component config → ESP System Settings → Channel for console output** 调整主/次控制台。
- 串口日志里不会输出 Wi‑Fi 密码或管理员密码；请勿把包含敏感 SSID 的日志公开贴出。

### 常见故障速查

| 症状 | 优先检查 |
| --- | --- |
| 上电反复在串口打印重启 / 热点时有时无 | 换 ≥1A 电源与短数据线；检查 5V 供电是否被下游设备拉低。 |
| 上游一直“正在连接” | 上游是否 2.4 GHz、SSID/密码是否正确、信号是否太弱；暂时把热点放在板子旁边测试；查看串口中的 `reason`。 |
| 上游已连接但客户端打不开网页 | 下游 DNS 是否正常；用 IP（如 `ping 223.5.5.5`）测试；确认上游没有客户端隔离/共享限制；检查 `192.168.77.0/24` 冲突。 |
| 能 ping 通但网页慢 | 单射频 2.4 GHz 干扰、上游信号、信道拥挤、客户端过多；换上游信道/靠近上游；不要对性能抱太高期望。 |
| 管理页密码不对 | 确认不是 Wi‑Fi 密码；管理员密码是首次配置时单独设置的那个。忘了就按第 6 节清 NVS。 |
| 修改设置后连不上 | 确认刚改的下游 SSID/密码；等 10 秒；按 RESET；必要时重新刷合并镜像。 |
