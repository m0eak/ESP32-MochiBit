<div align="center">

<img src="assets/processed/mochi_happy_x8.png" width="112" alt="ESP32-MochiBit">

# ESP32-MochiBit

### 一块随身小方屏，装下可无限扩展的开源像素电子宠物。

**纯黑发光 480×480 AMOLED 点阵美学 · 原创 8-bit 音效 · 摇晃孵蛋与昼夜勿扰。**<br>
宠物（`.tspr`）、食物（`.mfd`）、沙箱小游戏（`.mgm`）全部热插拔，手机连热点或家里 Wi-Fi 即可逛社区商店一键安装。<br>
零服务器 Web OTA 空中升级 + `.msav` 存档备份，不重刷固件也能长期陪伴。

![Version](https://img.shields.io/badge/firmware-v1.4.9-111111) ![License](https://img.shields.io/badge/license-GPLv3-111111) ![ESP-IDF](https://img.shields.io/badge/ESP--IDF-v5.5.5-111111) ![C++17](https://img.shields.io/badge/core-C%2B%2B17-111111) ![MochiVM](https://img.shields.io/badge/sandbox-MochiVM_v1-111111)<br>
![Waveshare 2.16 AMOLED](https://img.shields.io/badge/Waveshare_2.16%22_AMOLED-Hardware_Verified-0077cc) ![ST7789 3-Btn](https://img.shields.io/badge/ST7789_240%C3%97240-Reference_Port_(Build_Only)-8a6d3b) ![Web Sim](https://img.shields.io/badge/Browser_Simulator-1%3A1_Zero_Deps-555555)

**[项目官网 & 在线试玩](https://m0eak.github.io/ESP32-MochiBit/)** &nbsp;·&nbsp; **[快速上手](#快速上手)** &nbsp;·&nbsp; **[在线互动说明书](https://m0eak.github.io/ESP32-MochiBit/manual/)** &nbsp;·&nbsp; **[完整调试版模拟器](https://m0eak.github.io/ESP32-MochiBit/sim/)** &nbsp;·&nbsp; **[固件 Releases](https://github.com/m0eak/ESP32-MochiBit/releases)** &nbsp;·&nbsp; **[制作插件](#制作与分享社区插件)** &nbsp;·&nbsp; **[源码编译](#从源码编译与本地开发)**

<br>

<img src="docs/manual/rendered/main_room_guide.png" width="880" alt="ESP32-MochiBit 主界面与顶部三颗物理按键图解">

</div>

<br>

## 为什么做 ESP32-MochiBit？

大多数 DIY 电子宠物把角色和玩法硬编码在固件里，换一只宠物就要重新装环境、编译、整包刷机。ESP32-MochiBit 把**固件引擎**和**社区内容**彻底拆开：

- **一芯三风动态点阵**：80×80 逻辑像素经自研 `DisplayViewport` + `DotBlitter` 直刷 40 行内部 DMA 分带（仅 38.4 KB，零全屏帧缓冲），一键切换 **AMOLED 纯黑发光 / 复古绿底 LCD / 现代全彩网格** 三套风格。
- **三类插件热插拔 + 安全沙箱**：宠物 `.tspr`（4 帧轻量 / 12 帧原生三阶进化）、食物 `.mfd`、小游戏 `.mgm` 全部存放在独立 LittleFS 分区；社区小游戏运行在确定性 **MochiVM v1** 沙箱内（指令 + 像素 + 15 ms 墙钟三重硬预算 + 单包熔断），绝不会拖死主系统。
- **手机无线管理 + 零服务器 Web OTA**：手表内置 WPA2-PSK 热点 `MOCHI-AP`（每会话随机密码 `MOCHI<PIN>`）与家里 Wi-Fi LAN 双模门户，统一 4 位 PIN 解锁后即可逛 **宠物 / 食物 / 小游戏** 社区商店（自动检测插件更新）、导出/恢复 `.msav` 存档，以及双槽防变砖 Web OTA。
- **有温度的养成与双板架构**：`EGG → BABY → CHILD → ADULT` 四阶段、`COZY / HARD` 难度、22:00~07:00 真正勿扰、成年满 5 天挥手送别留新蛋；已在 **Waveshare 2.16" AMOLED（16 MiB）** 真机完成全链路实测，另提供 **4 MiB 无 PSRAM ST7789 三键参考样板**（目前仅通过编译与单测，尚未真机实测）及零依赖浏览器 1:1 模拟器。

<div align="center">

| AMOLED 纯黑发光点阵 | 复古绿底 LCD 仿真 | 现代全彩网格 | 状态页与多宠切换 |
| :---: | :---: | :---: | :---: |
| <img src="assets/processed/sim_480_amoled_glow.png" width="190" alt="AMOLED Glow"> | <img src="assets/processed/sim_480_retro_lcd_eat.png" width="190" alt="Retro LCD"> | <img src="assets/processed/sim_480_color_grid_happy.png" width="190" alt="Color Grid"> | <img src="assets/processed/sim_480_stats.png" width="190" alt="Stats"> |

</div>

---

## 快速上手

### 1 · 零硬件先体验：项目官网 & 在线试玩

直接访问 **[项目官网 & 在线试玩](https://m0eak.github.io/ESP32-MochiBit/)**（纯净真机外观 `?embed=1` 嵌入试玩），或打开 **[完整调试版模拟器 `/sim/`](https://m0eak.github.io/ESP32-MochiBit/sim/)** / 离线单文件 [`platform/sim_web/index.html`](platform/sim_web/index.html)，即可完整体验 1:1 点阵渲染、Web Audio 8-bit 音效、摇晃孵蛋、投喂、小游戏、毕业送别留蛋，以及直接拖入 `.tspr` / `.mfd` / `.mgm` / PNG 图片本地试玩。支持键盘快捷键：`Space` 摇晃 · `T` 切换主题 · `S` 状态页 · `P` 息屏 · `W` 计步 · `=` 快进 1 小时 · `←/→/Enter/Esc` 操作小游戏。

### 2 · 网页 1 分钟刷机（无需安装任何开发环境）

先记住两句话就够了：**第一次给板子装本固件 → 选 `*_full.bin`，Flash Address 填 `0x0`；以后日常升级 → 直接在手表门户走线上 Web OTA（免线免地址，已内置官方源 `https://m0eak.github.io/ESP32-MochiBit/ota/latest.json`），或 USB 选 `*_app.bin`，Flash Address 填 `0x20000` 且绝不勾选 `Erase all`。**

> 当前 **[GitHub Releases](https://github.com/m0eak/ESP32-MochiBit/releases)** 预编译固件与在线 OTA 仅发布已全链路真机实测的 **Waveshare 2.16" AMOLED** 版本（`waveshare_s3_amoled_216_v*_*.bin`）；`esp32s3_st7789_240_3btn` 参考样板请从源码自行编译。

| 你的情况 | 要下载/选用的文件 | Flash Address | `Erase all` | 宠物存档 & Wi-Fi (`nvs`) | 已装插件 (`pets`) |
| :--- | :--- | :---: | :---: | :---: | :---: |
| **首次刷机**（从小智 / 原厂等其他固件转入，或分区表变动） | `waveshare_s3_amoled_216_v*_full.bin`（`0x0` 合并全量包） | **`0x0`** | 建议勾选 | **会清空**（全量包在 `0x9000~0x19000` 填充了 `0xFF`，不勾也会清 `nvs`） | 勾选则清空，不勾保留 |
| **日常无损升级（推荐）**（板子已是本固件） | 手表门户线上 Web OTA / 或 `waveshare_s3_amoled_216_v*_app.bin` | 免地址 / USB 填 **`0x20000`** | **绝对不要勾选** | **100% 完整保留** | **100% 完整保留** |

只需一根 **支持数据传输的 USB-C 数据线** 和 **Chrome / Edge 浏览器**，按下面 5 步即可完成刷机：

1. **下载对应固件包**：打开 **[GitHub Releases 最新版本](https://github.com/m0eak/ESP32-MochiBit/releases/latest)**：
   - **首次刷机**下载全量合并包：`waveshare_s3_amoled_216_vX.Y.Z_full.bin`；
   - **保留存档 USB 升级**下载纯程序包：`waveshare_s3_amoled_216_vX.Y.Z_app.bin`。
2. **连接开发板到电脑**：用带数据传输功能的 USB-C 线连接板子与电脑（正常开机状态下 ESP32-S3 原生 USB 会自动暴露 `USB 串行设备 (COMx)`，工具会自动软复位进下载模式，无需手动按按键）。
3. **打开乐鑫官方网页烧录器**：用 Chrome 或 Edge 访问 **[https://espressif.github.io/esptool-js/](https://espressif.github.io/esptool-js/)**（WebSerial 要求 HTTPS）。
4. **选好参数并写入**：
   - **Baudrate** 选择 **`115200`**（ESP32-S3 原生 USB 实际走全速传输，选 `115200` 握手最稳不卡 Stub）；
   - 点击 **`Connect`** → 在浏览器弹窗中选中 **`USB 串行设备 (COMx)`** → 等下方黑框终端打印 `Stub running...` 和 `Flash ID: 184020`；
   - **务必改对 Flash Address**（网页默认值 `0x1000` 是错的）：
     - 刷 `*_full.bin` 首次安装 → 改为 **`0x0`**；
     - 刷 `*_app.bin` 保留存档升级 → 改为 **`0x20000`**；
   - 点击 **选择文件** 选中刚才下载的 `.bin`；
   - 保持 `Flash Mode / Frequency / Size` 为 **`keep / keep / keep`**；
   - **`Erase all` 开关**：仅首次从其他固件转入时建议勾选；**保留存档升级务必保持未勾选**；
   - 点击 **`Program`** 等待进度条到 100% 且终端出现 `Hash of data verified`。
5. **断电重启开机**：点击 **`Disconnect`**，**拔掉 USB-C 线再重新插上**，屏幕随即点亮（首次刷机进入时间/时区引导页；`0x20000` 升级直接回到宠物房间，存档与已装插件都在）。

> **开机自检、OTA 后切回 USB 与常见排障**
> - **查看开机自检日志**：正常开机后在 `esptool-js` 页面下方 **Console** 选 `115200` 点 **Start**，看到 `Waveshare 2.16 AMOLED ready (AXP=1 RTC=1 IMU=1 SPK=1 LFS=1)` 即代表全部外设自检通过。
> - **走过 Web OTA 后改用 USB 刷 `0x20000`**：若手表已通过 Web OTA 切到 `ota_1`，之后想改用 USB 刷回 `ota_0` 且保留存档，请在 `esptool-js` 里再点一次 `Add file`，同时向 **`0x19000`**（4 MiB 板为 `0xF000`）写入 Release 里附带的 8 KiB `waveshare_s3_amoled_216_ota_data_initial.bin`（不要勾选 `Erase all`）。
> - **Windows 扫不到 `COMx` 串口**：优先换一根确认带数据功能的 **USB-A 转 Type-C** 线；若接了锂电池，先长按中键 `PWR` 6~8 秒彻底关机，再按住顶部左键 `GPIO0 / BOOT` 插电；也可在 PowerShell 运行 `Get-PnpDevice | Where-Object { $_.InstanceId -match '303A' } | Format-Table Status, Class, FriendlyName` 检查串口是否被 `usbipd` 占用或需在设备管理器重装其父节点 `USB Composite Device`。
> - **救砖兜底（硬件无法刷砖）**：完全断电（含拔电池）→ **按住顶部左键 `GPIO0 / BOOT` 不放** → 插上 USB 线 → 松开即强制进入芯片 ROM 下载模式，按上述步骤重刷即可。

### 3 · 手机连手表热点：传宠、逛商店、备份与 OTA

1. **手表开启门户**：按 **顶部左键**（或点顶部时钟栏）进状态页 → 点 **`SET>`** → 在第 1 页 `SYS` 点 **`AP>`**。
2. **手机连接解锁**：
   - 未配家里 Wi-Fi 时连加密热点 **`MOCHI-AP`**（密码为手表屏幕显示的 **`MOCHI<4位PIN>`**），打开 `http://192.168.4.1/`；
   - 配好家里 2.4 GHz Wi-Fi 后自动切为 **`WIFI LAN ON`**，手机同网访问屏幕显示的局域网 IP 即可同时连外网逛商店；
   - 输入屏幕上的 **4 位 PIN** 一次解锁（连续输错 5 次将锁定当前会话，手表退出重开热点即刷新），页内自动为手表硬件 RTC 校时；v1.4.4 起采用呼应真机 AMOLED 点阵的「掌上像素硬件伴侣」界面（4 格 PIN 槽、吸顶导航与分段发光 OTA 进度条）。
3. **4 大功能 Tab**：
   - **本机管理**（宠物 / 食物 / 小游戏）：上传 `.tspr` / `.mfd` / `.mgm` 或直接选一张 PNG/JPG 自动打包 4 帧宠物（重名触发 `409` 弹窗确认覆盖）；免重启切换 / 删除；
   - **社区商店**：同一数据源（GitHub Topic / 本地 Forgejo / 统一 `registry.json`）下按宠物 / 食物 / 小游戏三类浏览一键安装，通过整包 CRC32 自动检测已装插件是否有新版本可升级；
   - **系统维护**（固件升级 OTA / 存档备份 `.msav`）：默认已内置官方更新源 `https://m0eak.github.io/ESP32-MochiBit/ota/latest.json`（支持临时覆盖与一键恢复默认），亦可离线上传本地 `*_app.bin` 升级或导出/导入 92 字节版本化 `.msav` 存档；
   - **Wi-Fi**：扫描保存或清除家里 Wi-Fi（户外断网自动回退 `MOCHI-AP`）。
4. 用完点手表屏幕 **`EXIT AP`** 彻底关闭 Wi-Fi 零待机耗电。

---

## 操作指南与界面图解

完整的交互式与静态图文操作说明见 **[在线交互说明书](https://m0eak.github.io/ESP32-MochiBit/manual/)** 与 **[《ESP32-MochiBit 玩家使用手册》](docs/user-manual.md)**（离线网页原件位于 [`docs/manual/index.html`](docs/manual/index.html)）。

<div align="center">

| 养成状态页（`FOOD / MOOD / 换宠 / SET>`） | 2×2 分页食物菜单 |
| :---: | :---: |
| <img src="docs/manual/rendered/stats_guide.png" width="430" alt="状态页图解"> | <img src="docs/manual/rendered/food_menu_guide.png" width="430" alt="食物菜单图解"> |

</div>

- **顶部三颗物理按键（Waveshare 2.16" 白色方盒，屏幕朝正面）**：
  - **左键（`GPIO0 / BOOT`）**：一键打开 / 退出状态页，在菜单/设置/小游戏/Wi-Fi 门户内也可作为返回键（断电按住插 USB 进 ROM 救砖下载模式）；
  - **中键（`PWR / AXP2101`）**：短按锁屏息屏 / 唤醒亮屏（Wi-Fi 门户与毕业送别期间自动防误触）；
  - **右键（`GPIO18 / USER`）**：一键循环切换三套点阵主题。
- **无触控三键板（`esp32s3_st7789_240_3btn`）**：`GPIO4` 左选 / `GPIO6` 右选，`GPIO5` 短按确认、长按 `≥ 700 ms` 返回（全场景导航与小游戏均完整适配）。
- **底部 5 个触控功能槽**：饭团（2×2 食物菜单）· 水滴/针筒（冲便便 / 治病）· 手柄（2×2 小游戏菜单，统一 ≥60% 过关 + 结算防误触，示范游戏 `CATCH` 支持左右半屏触控与 5 车道循环穿越）· 月亮（手动睡觉/唤醒）· 调色盘（切换主题）。
- **缺失插件兜底**：哪怕刷机清空了外置宠物分区或删掉了当前宠物包，手表会自动用内置 `MOCHI` 替身渲染并**完整保留存档里的原物种 ID**；门户顶部横幅提供一键「去商店找原宠物安装（自动置顶标 `原存档匹配`）」与「永久切回 MOCHI」，重装原宠物后自动无损回归。

---

## 制作与分享社区插件

无需改固件、无需装 ESP-IDF，即可制作宠物、食物与沙箱小游戏并发布到 GitHub 社区商店：

| 插件类型 | 文件格式 | 社区 GitHub Topic | 制作规范（人类与 AI 通用） |
| :--- | :---: | :---: | :--- |
| **自定义宠物** | `.tspr`（4 帧 ~4 KB / 12 帧 ~12 KB） | `esp32-mochibit-pet` | [`docs/create-pet-spec.md`](docs/create-pet-spec.md) |
| **自定义食物** | `.mfd` v1（≤ 824 B，1~3 帧） | `esp32-mochibit-food` | [`docs/create-food-spec.md`](docs/create-food-spec.md) |
| **自定义小游戏** | `.mgm` v1（≤ 8 KiB，MochiVM 字节码） | `esp32-mochibit-game` | [`docs/create-game-spec.md`](docs/create-game-spec.md) |
| **AI Agent 专用 Skill** | 一键自动制作、打包、校验与发布 | — | [`.agents/skills/mochibit-creator/SKILL.md`](.agents/skills/mochibit-creator/SKILL.md) |

<details>
<summary><strong>展开：Python 一键制宠、打包校验与社区发布命令</strong></summary>

```bash
pip install pillow numpy

# 轻量 4 帧宠物（2×2 精灵表）
python3 tools/asset_pipeline.py \
  --input assets/raw/my_pet_2x2.png --mode sheet2x2 --size 32 --colors 8 \
  --out-dir assets/processed --prefix mypet

# 完整三阶 12 帧宠物（4 列 × 3 行精灵表；原生 1x 像素图请加 --pitch 1）
python3 tools/asset_pipeline.py \
  --input assets/raw/my_pet_4x3.png --mode sheet4x3 --size 32 --colors 10 \
  --out-dir assets/processed --prefix mypet

# 推送到 GitHub 公开仓前做零依赖本地校验（支持宠物 / 食物 / 小游戏）
python3 tools/pet_registry_indexer.py --validate-local /path/to/ESP32-MochiBit-Plugin-Repo
```

> 给公开仓库打上对应 Topic（`esp32-mochibit-pet` / `esp32-mochibit-food` / `esp32-mochibit-game`）后，主仓库的 [`.github/workflows/update-pet-registry.yml`](.github/workflows/update-pet-registry.yml) 与手表「社区商店」会自动发现收录。

</details>

---

## 从源码编译与本地开发

### 1 · 编译 ESP32-S3 双板固件（ESP-IDF v5.5.5+）

所有板型共享同一套 `firmware/` 工程，通过 `-DBOARD=<slug>` 隔离驱动与配置（切板编译请串行执行，使用独立 `-B` 构建目录）：

```bash
cd firmware

# Waveshare 2.16" AMOLED（16 MiB Flash + 8 MiB PSRAM）
idf.py -B build_waveshare_216 -DBOARD=waveshare_s3_amoled_216 build

# 通用 4 MiB 无 PSRAM ST7789 240×240 三键参考样板（已通过编译与单测，尚未真机实测）
idf.py -B build_st7789_240 -DBOARD=esp32s3_st7789_240_3btn build

# 串口无损升级（仅写 App 分区，100% 保留 NVS 存档与 LittleFS 插件）
idf.py -B build_waveshare_216 -p <PORT> app-flash monitor

# 导出首次 0x0 合并全量包
idf.py -B build_waveshare_216 -DBOARD=waveshare_s3_amoled_216 merge-bin -o waveshare_s3_amoled_216_full.bin
```

### 2 · PC 端回归测试（40 组 C++17 单测 + 28 组 Python 校验单测）

无需 ESP-IDF，仅需 `cmake` + C++17 编译器 + Node.js / Python 3：

```bash
cmake -B build && cmake --build build -j && ctest --test-dir build --output-on-failure
python3 -m unittest discover -s tests -p "test_*.py" -v
```

### 3 · CI 回归与自动发版流水线

- **[`.github/workflows/ci-tests.yml`](.github/workflows/ci-tests.yml)**：每次 `push` / PR 自动执行 PC C++17 CTest、28 项 Python 工具测试，以及官网 `platform/site/site.js` / `wifi_portal.cpp` / `sim_web/index.html` / `docs/manual/*` 的 Node JS 语法校验；
- **[`.github/workflows/release-ota.yml`](.github/workflows/release-ota.yml)**：基于单一版本源 [`firmware/CMakeLists.txt`](firmware/CMakeLists.txt)（`PROJECT_VER`）与 [`tools/release_version.py`](tools/release_version.py) 驱动发版——修改 `PROJECT_VER` 推送到 `main`（或手动 `workflow_dispatch` 选择 `patch/minor/major/custom`）会自动校验版本防降级、打同名 Git Tag、构建已实测机型（`waveshare_s3_amoled_216`）的 `*_app.bin` 与 `*_full.bin` 发布 GitHub Release（未实测的 `esp32s3_st7789_240_3btn` 在发版矩阵中暂注释保留），并部署官网根页面以及近 4 个版本的 `/ota/`、`/manual/` 与 `/sim/` 到 GitHub Pages。

---

## 硬件外设、分区与项目文档

> [!NOTE]
> **实机测试范围说明**：作者目前**仅在 Waveshare ESP32-S3-Touch-AMOLED-2.16（SKU 33969，16 MiB Flash + 8 MiB PSRAM）这一款机型上完成了全链路真机实测**（含触控、顶面三键、ES8311 音频、QMI8658 IMU、PCF85063 RTC、LittleFS 热装插件、Wi-Fi 门户与双槽 Web OTA），因此 GitHub Releases 与线上 OTA 清单目前仅自动发布该机型固件。  
> 另一款 `esp32s3_st7789_240_3btn`（4 MiB Flash / 0 PSRAM / ST7789 240×240 无触控三键）目前为**参考适配样板**，已通过 ESP-IDF v5.5.5 编译、1.5 MiB OTA 分区余量验证与 PC 回归测试，但**尚未在实体开发板上实测**（已在发版工作流中暂注释关闭）——如果你手头有该类硬件，欢迎拉取源码按需核对引脚自行编译并提 Issue / PR 一起完善！

| 模块 | 芯片 / 总线（Waveshare SKU 33969） | 固件实现 |
| :--- | :--- | :--- |
| 主控与内存 | ESP32-S3R8 (240 MHz) | 8 MB Octal PSRAM + 16 MB QIO Flash（另支持 4 MB / 0 PSRAM 板型） |
| 显示屏 | 2.16" 480×480 AMOLED (CO5300, QSPI) | `DotBlitter` 40 行内部 DMA 分带直刷（38.4 KB），45 秒自动息屏防烧屏 |
| 触控 | CST9217 / CST9220 (I²C) | `DisplayViewport::map_touch` 精准反算，首点亮屏防误触 |
| 物理按键 | 顶部左 `GPIO0/BOOT` / 中 `PWR` / 右 `GPIO18/USER` | 左键状态页/返回 · 中键锁屏/唤醒 · 右键切换主题 |
| 电源与时钟 | AXP2101 (`0x34`) + PCF85063 (`0x51`) | 真实电量与充电状态、断电走时 UTC 硬件 RTC + 门户自动校时 |
| 传感与音频 | QMI8658 (6 轴) + ES8311 (I²S 16 kHz) | 摇晃孵蛋/互动/计步 + 独立异步音频任务合成 8-bit 音效 |
| 存储与无线 | LittleFS + Wi-Fi APSTA | 非破坏挂载 `/pets` 原子写盘 + WPA2 SoftAP / 家里 Wi-Fi 统一 PIN 门户 |

| 分区名 | 偏移（16 MiB） | 大小（16 MiB / 8 MiB / 4 MiB） | 用途 |
| :--- | :--- | :---: | :--- |
| `nvs` | `0x009000` | 64 KB / 64 KB / 24 KB | 双槽 CRC32 掉电安全存档与 Wi-Fi 配置 |
| `otadata` | `0x019000`（4M 为 `0x00F000`） | 8 KB | 双槽 OTA 启动记录与回滚确认 |
| `ota_0` / `ota_1` | `0x020000` / `0x320000` | 各 3 MB / 2 MB / 1.5 MB | 双槽防变砖 Web OTA |
| `pets` | `0x620000`（8M 为 `0x420000`，4M 为 `0x320000`） | **9.875 MiB** / 3.875 MiB / 896 KiB | 外部 `.tspr` / `.mfd` / `.mgm` 插件存储 |

**完整技术文档索引**：
- [更新日志（Changelog）](CHANGELOG.md) · [玩家图文使用手册](docs/user-manual.md) · [项目进度与接口契约](docs/pet-upload-and-roadmap.md) · [管理门户 UI 视觉升级报告](docs/portal-ui-redesign-report.md)
- [v1.3/v1.4 插件架构与安全边界](docs/v1.3-plugin-architecture-design.md) · [零服务器 Web OTA 规范](docs/ota-design.md) · [`.msav` 存档备份规范](docs/save-backup-design.md)

<details>
<summary><strong>展开：代码目录结构与核心架构说明</strong></summary>

```text
ESP32-MochiBit/
├── core/                        # 硬件无关 C++17 核心引擎（PC 与所有 ESP32 板共享 100% 代码）
│   ├── app.{hpp,cpp}            # 场景状态机、HUD、仪式动画、触控/三键分发、息屏保护与自动存档
│   ├── assets/                  # 内置 MOCHI、PetRegistry、FoodRegistry 与流式校验器
│   ├── games/                   # IMiniGame 接口、GameRegistry、内置猜左右与 MochiVM v1 沙箱
│   ├── audio/chiptune_synth.hpp # 16 kHz 方波 8-bit 音效合成器
│   ├── engine/                  # 宠物数值状态机、昼夜勿扰与双槽 CRC32 存档编解码
│   ├── ota/ota_image_check.hpp  # 擦写前镜像头 / 板型描述符 / SHA-256 强校验
│   └── render/                  # 80×80 逻辑画布 + DisplayViewport 动态分带查表放大器 + 字库
├── hal/hal_interface.hpp        # 统一硬件抽象接口
├── firmware/                    # 统一 ESP-IDF v5.5.5+ 多开发板固件工程（-DBOARD=<slug>）
│   ├── components/mochi_core/   # 编译 core/ 的 ESP-IDF 组件包装
│   ├── components/mochi_esp_common/ # NVS 存档、LittleFS 插件库、4-Tab APSTA 门户与 Web OTA
│   ├── boards/                  # waveshare_s3_amoled_216 & esp32s3_st7789_240_3btn
│   ├── partitions/              # partitions_4mb.csv / partitions_8mb.csv / partitions_16mb.csv
│   └── main/                    # 极薄入口 + .rodata_custom_desc 板型身份描述符
├── platform/
│   ├── sim_pc/                  # PC 无头 480×480 渲染器 & 可选 SDL2 桌面模拟器
│   └── sim_web/index.html       # 零依赖浏览器 1:1 交互模拟器
├── .agents/skills/mochibit-creator/ # AI Agent 专用制宠 / 制食 / 制游戏 Skill
├── community/registry.json      # GitHub Actions 自动校验生成的社区统一插件索引
├── docs/                        # 玩家说明书（含可交互源码）、三类插件规范与架构文档
├── tests/                       # 40 组 C++17 核心单测 & 28 组 Python 插件/OTA/版本单测
├── tools/                       # asset_pipeline / pack_mfd / mgm_compiler / pet_registry_indexer / pack_ota_release
└── assets/                      # 原创像素原图、清洗后 .tspr 与 480×480 实机预览图
```

- **解耦设计**：引擎走双槽 `ota_0/ota_1`（带自动回滚），所有外部资产走独立 LittleFS 分区并采用 `.tmp → fsync → rename` 原子写入，非破坏性挂载绝不在常规启动静默格式化。
- **零全屏帧缓冲**：片内 SRAM 仅维护 6.4 KB 逻辑画布，每帧由 `DotBlitter::blit_band()` 直刷 40 行内部 DMA 带（38.4 KB），既锐利省电又兼容 0 PSRAM 开发板。

</details>

---

## 许可证与原创声明

- **开源协议**：本项目固件、核心引擎、模拟器与工具链采用 **[GNU General Public License v3.0 (GPLv3)](LICENSE)** 开源。个人 DIY 与社区分享完全免费；任何分发或随硬件预刷售卖修改版固件的组织/商家，必须严格遵守 GPLv3 保留原作者署名、公开全部修改源码且不得对硬件施加锁死限制，严禁闭源魔改或冒用官方名义。
- **社区插件豁免说明**：由玩家或第三方独立创作的外部数据包（`.tspr` 宠物、`.mfd` 食物、`.mgm` MochiVM 小游戏字节码）仅通过公开二进制协议与固件交互，**不受主固件 GPLv3 传染**，创作者可自由决定其作品的版权与授权方式。
- **原创与合规声明**：本项目内置角色（`MOCHI / POYO / REX`）、点阵界面图标、8-bit 合成旋律与代码均为独立原创实现，**不包含任何第三方商业游戏的 ROM、角色美术、音频或商标素材**。社区创作者在分享自定义插件时，请同样遵守原创与版权规范。
