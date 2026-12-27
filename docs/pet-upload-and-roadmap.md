# ESP32-MochiBit 项目进度总览、传宠接口契约与后续路线图

> 适用硬件：双板统一固件工程——**Waveshare ESP32-S3-Touch-AMOLED-2.16**（16 MiB Flash + 8 MiB PSRAM + 480×480 触控 AMOLED）与 **4 MiB 无 PSRAM ST7789 240×240 三键样板**（`esp32s3_st7789_240_3btn`）
> 底层架构：`ota_0 / ota_1` 双槽防变砖 Web OTA + 独立 LittleFS `pets` 分区（16M 为 `9.875 MiB`，8M 为 `3.875 MiB`，4M 为 `896 KiB`）热插拔三类插件（`.tspr` 宠物 ≤32 + 内置 `MOCHI`、`.mfd` 食物 ≤32 + 4 种内置、`.mgm` 沙箱小游戏 ≤16 + 内置 `guess_lr`）
> 当前进展：**v1.4.5（默认分支 `main`，`firmware/CMakeLists.txt` 默认 `PROJECT_VER=1.4.5`）：已完成 Phase 1~4 模块化三类插件与社区商店、v1.4.1 60% 过关与防误触结算、v1.4.2 商店整包 CRC32 升级检测、v1.4.3 `CATCH` 5 车道吃豆人循环穿越 + 缺失宠物横幅双直达按钮、v1.4.4 掌上像素硬件伴侣风格门户 UI 全面升级（详规见 [docs/portal-ui-redesign-report.md](./portal-ui-redesign-report.md)）、v1.4.5 内置官方 GitHub Pages OTA 更新源（`https://m0eak.github.io/ESP32-MochiBit/ota/latest.json`）与公开发布脱敏、GPLv3 开源协议、8 页交互与静态图文说明书（[docs/user-manual.md](./user-manual.md)）及 CI/自动打 Tag 发版流水线；40 组 C++17 单测、28 组 Python 单测与双板 ESP-IDF v5.5.5 编译全绿。**

---

## 一、项目整体完成度盘点

### ✅ 已完成（可真机直接玩）

1. **核心引擎与养成系统（`core/`）**
   - [x] `0·EGG → 1·BABY → 2·CHILD → 3·ADULT` 四阶段完整成长与 3 条成年分支（皇冠优等 / 元气星派 / 佛系甜心）
   - [x] **COZY 温馨模式（默认） / HARD 硬核模式** 机内随时手动切换
   - [x] **22:00 ~ 07:00 真勿扰**：不掉饥饿、不拉便便、不生病、不亮屏出声、夜间进化顺延至 07:00，夜间孵化/唤醒 5 秒后自动入睡
   - [x] **2×2 可翻页食物菜单（`FoodMenu`：主食饭团/鸡腿 + 甜品饮料/蛋糕，外置 `.mfd` 从第 2 页起按 2×2 排布）与小游戏菜单（`GameMenu`：内置猜左右 + 最多 16 个外置 `.mgm`，同一套 2×2 分页布局）**、4 种独立进食像素造型、吃饱摇头拒绝（程序化镜像翻转 + `FULL!` / `X` + 拒绝双音，无需改动 4/12 帧 `.tspr` 格式）
   - [x] **全链路状态叠加保护**：进食/拒食/清洁/进化动画互斥、进化期屏蔽菜单与摇晃、睡觉禁毕业、毕业 3.4s 走秀冻结分钟模拟防拉屎/生病/入睡、菜单/小游戏跨 22:00 入睡自动收回主房间
   - [x] 喂食张嘴连吃 3 口动画、右侧竖排跳舞便便 + 冲水波浪扫屏 + 开心三连跳反馈、5 局 3 胜猜左右小游戏、首次开机时间/时区引导页
   - [x] 成年满 120h 触发 `TRIP!` 预告 → `BYE BYE!` 告别仪式 → 触摸送别走出屏幕留蛋并随机抽中另一只已安装宠物
   - [x] 双槽 CRC32 掉电安全 NVS 存档（支持 5 档音量与 5 档亮度向后兼容编码，刷 `0x20000` 或 OTA 无损升级 100% 保留进度）

2. **渲染、音频与多板基础（阶段 1 已闭环）**
   - [x] `DisplayViewport` 动态整数缩放（`1×..6×`、圆屏内接安全区、CO5300 偶数对齐、黑边拒触）
   - [x] `DotBlitter::blit_band()` 40 行内部 DMA 分带直出（`38.4 KB`，彻底省去 460.8 KB PSRAM 全屏帧缓冲），三套主题（AMOLED 纯黑发光 / 复古绿底 LCD / 现代全彩网格）
   - [x] 统一语义动作 + 全部 8 个场景无触屏三键导航（`MainRoom / StatsOverlay / MiniGame / Settings / WifiSync / Graduation / FoodMenu / GameMenu`，`NavLeft / NavRight / NavOk / NavBack`）
   - [x] 原创 16 kHz 8-bit 合成器 + **5 档音量调节（`VOL:0` ~ `VOL:4`）** 与 ES8311 硬件 DAC 分档调音/静音
   - [x] **5 档屏幕感知亮度调节（`12% / 28% / 50% / 75% / 100%`）**（Waveshare CO5300 QSPI `0x51` + ST7789 LEDC PWM，复用 `SaveRecord::theme_id` 高 4 位零破坏兼容老存档）+ **防误触 3 页分页 Settings（`SYS 1/3` / `TIME 2/3` / `GAME 3/3`，分钟纯 ±1，明确 `< BACK >` 安全返回）** + **精简状态页（只读 `G# #H` + 固定 `SET>`）**
   - [x] **中键 `PWR` 短按一键息屏/唤醒**（AXP2101 `PWRON` IRQ 驱动，Wi-Fi 门户与毕业走秀期自动防误息屏）

3. **多开发板固件工程与驱动（`firmware/`）**
   - [x] `firmware/components/mochi_core` + `firmware/components/mochi_esp_common`（NVS 存档、LittleFS 2 KiB 流式宠库、4-Tab APSTA 门户与 Web OTA 完全跨板复用）
   - [x] `firmware/boards/waveshare_s3_amoled_216`（CO5300 480×480 分带 DMA + CST9220 + AXP2101 + PCF85063 + QMI8658 + ES8311 + 16 MiB 分区，零破坏兼容 v1.0/v1.1 存档与 OTA）
   - [x] `firmware/boards/esp32s3_st7789_240_3btn`（通用 4 MiB Flash、无 PSRAM、240×240 ST7789 SPI 40 行 DMA 分带 + 3 键导航参考样板，零 Waveshare BSP 依赖）
   - [x] `firmware/partitions/` 三档模板：`4 MiB`（双 1.5 MiB OTA + 896 KiB pets）/ `8 MiB`（双 2 MiB OTA + 3.875 MiB pets）/ `16 MiB`（双 3 MiB OTA + 9.875 MiB pets）

4. **手机无线传宠、社区宠物商店、零服务器 Web OTA 与开发工具链**
   - [x] **APSTA 双模 Wi-Fi 门户**：支持纯 `MOCHI-AP`（`192.168.4.1`）离线传宠/OTA + 保存家里 2.4GHz Wi-Fi 自动接入局域网（屏幕 3×5 紧凑数字完整显示任意长度 IPv4），退出彻底关闭 Wi-Fi 零待机耗电
   - [x] **手机 4 个一级 Tab 管理页**（本机管理 / 社区商店 / 系统维护 / Wi-Fi，页内再分二级胶囊）：自动同步手机时间/时区、本地传 `.tspr` / 单图转码 / `.mfd` / `.mgm`、切换/删除宠物、**社区商店三分类（GitHub Topic `esp32-mochibit-pet` / `esp32-mochibit-food` / `esp32-mochibit-game`，或自定义 `registry.json` / `owner/repo` 直装）**、家里 Wi-Fi 配网、**零服务器 Web OTA（「系统维护 → 固件升级 (OTA)」在线 `latest.json` + 离线本地 `*_app.bin`）与 `.msav` 存档备份（「系统维护 → 存档备份 (.msav)」）**
   - [x] **第 1 轮零服务器 Web OTA 固件与发布流水线（局域网真机实测已通过）**：`.rodata_custom_desc`（偏移 `0x120`）`MochiBoardDesc` 板型强校验、独立 `OtaUpdater`（4 KiB 顺序写入、硬件 SHA-256、`esp_image_verify()`、首帧 12 band 全成功后再确认新槽 + `init` 失败自动回滚）、`tools/pack_ota_release.py` 全段/XOR/SHA-256 校验打包与 `.github/workflows/release-ota.yml`；已在 2.16" 真机实测通过 `ota_0 → ota_1` 切槽、NVS/Wi-Fi/LittleFS 保留及 `full.bin`/错板 `ST7789`/裸 `?sha256` 拦截
   - [x] 零依赖社区校验与聚合脚本（`tools/pet_registry_indexer.py`）+ GitHub Actions 定时索引（`.github/workflows/update-pet-registry.yml`）+ 完整制宠与社区规范文档（[docs/create-pet-spec.md](./create-pet-spec.md)）
   - [x] 浏览器 1:1 预演模拟器（`platform/sim_web/index.html`）+ **40 组 C++ 核心单测**（`tests/test_core.cpp` 内 40 个 `test_*` 用例）+ **28 组 Python 校验单测**（`.mgm` 3 + `.mfd` 5 + OTA 打包 7 + 社区索引 9 + 版本工具 4）+ `0x0` 首次全量包 & `0x20000` 保留存档无损升级包

---

### 🚧 待做事项（Roadmap Backlog，按推荐优先级）

#### P1 · 两轮核心工程主线（已由 Codex `gpt-6.2-sol` 评估定稿，详规见 [docs/ota-design.md](./ota-design.md)）
- [x] **第 1 轮：零服务器 Web OTA 代码、发布流水线与局域网真机实测（已闭环）**
  - [x] 2.16" 真机局域网 `ota_0 → ota_1 → ota_0` 双向切槽、取消回滚、NVS/Wi-Fi/LittleFS 保留、误传 `full.bin`/错板 `ST7789`/裸 `?sha256` 拦截，以及 HT20 锁频 2 小时挂机全包长 `56B~1400B` 0% 丢包实测通过；
  - [ ] 公网 GitHub Release + GitHub Pages CORS 实测（待正式发布公网仓库后验证）与断电回滚抽测（可选）；
- [x] **第 2 轮：多开发板目录拆分（已完成代码、双板编译与 Codex 6.2 审查修复闭环）**
  - 抽离 `firmware/components/mochi_core`、`firmware/components/mochi_esp_common` 与 `firmware/boards/`，按 `-DBOARD=<name>` 严格隔离依赖；
  - `PetRegistry` 改为元数据常驻 + 仅当前 1 只 active 宠物按需加载，`PUT /api/pets/{id}` 改为 `TsprStreamValidator` 2 KiB 流式写 `.tmp`，补齐 `4 / 8 / 16 MiB` 分区模板，已实测跑通 `waveshare_s3_amoled_216` 与 4 MiB 无 PSRAM `esp32s3_st7789_240_3btn` 双板零警告编译，并升级 `.github/workflows/release-ota.yml` 为双板发布矩阵。
- [x] **社区生态示范与本地 Forgejo 商店闭环**
  - 已用 Nano Banana + 清洗管线打造 2 套 12 帧原生三阶示范社区宠物仓库：`ESP32-MochiBit-Pet-Shiba`（奶油小柴犬）与 `ESP32-MochiBit-Pet-Bunny`（草莓奶团兔），并替换浏览器模拟器原有占位宠物；
  - `tools/pet_registry_indexer.py` 与手表「社区商店」门户已同时支持 **GitHub Topic / 自建 Forgejo（如 `http://192.168.x.x:3333`）/ 自定义 `registry.json`** 三种模式；
- [x] **存档导出 / 导入（`.msav` 版本化备份，详规见 [docs/save-backup-design.md](./save-backup-design.md)）**：
  - 92 字节显式小端 TLV 容器（`MSAV` v1 + `CORE` 分段 + CRC32），与 NVS v5 解耦且零 Wi-Fi 凭据泄露；`GET /api/save` 导出、`POST /api/save`（4 位屏幕 PIN + Commit-Before-Mutate 原子落盘 + 时区/睡眠对齐 + 未装物种回退 `mochi`）恢复，并支持与浏览器模拟器双向互导。
- [x] **v1.3 模块化插件架构与安全加固（Phase 1 + 2 + 3A + 3B，已由真正的 Codex 6.2 Sol 双路终审 `PASS`）**：
  - **Phase 1（`v1.3.0`）**：WPA2-PSK SoftAP（`MOCHI<4位PIN>`）+ 统一 PIN 入口交换 `X-Mochi-Token` + `Host`/`Origin` 校验 + 自定义高危确认框；LittleFS 非破坏挂载 + `OtaBootState` 锁存写门控（含 Waveshare PCF85063 延迟刷写与 `app_mutex` 串行化）；单条 108B CRC32 Wi-Fi 凭据 Blob（`creds_v1`）；缺失宠物 `desired_species_id_` 全链路保留与重装自动恢复 + `.tmp` 预解码/预留 33 槽零堆分配发布。
  - **Phase 2（`v1.3.1`）**：`DotBlitter` 256 槽子调色板持久化与主题重映射；LittleFS `/pets/foods/*.mfd` 块对齐 507 预算 + `FoodRegistry` + 门户「我的食物」管理 + 模拟器 `.mfd` 支持。
  - **Phase 3A（`v1.3.2`）**：`IMiniGame` / `GameRegistry` 宿主与异常熔断机制，将内置「猜左右 `L / R`」彻底剥离为独立保底插件。
  - **Phase 3B（`v1.3.3`）**：`MochiVM` v1 确定性沙盒（C++ & JS 逐帧同构、指令/绘图/像素/音效/15 ms 墙钟预算、零堆分配 `FixedFaultReason` 与静态错误验证）、`tools/mgm_compiler.py`、`/pets/games/*.mgm` 门户管理与示范游戏 `CATCH`；全面移除业务侧 `new (std::nothrow)` 消除 `-fno-exceptions` 0-PSRAM 潜在 `abort()`。
  - **门户 UI 重构（`v1.3.4`）**：按 Flash 友好原则重构为 4 一级 Tab（`本机管理` / `社区商店` / `系统维护` / `Wi-Fi`）+ 页内紧凑二级胶囊（宠物/食物/小游戏、OTA/存档分离），零通信逻辑改动，仅增 `+3.7 KB` Flash，390px 手机视口 E2E 零溢出。
  - **Wi-Fi RX & OTA 稳定性加固（`v1.3.5`）**：针对长时间运行后 802.11n RX ≥400B 丢包断崖，双板关闭 `AMPDU_RX/TX`、锁定 802.11b/g、开启 `PHY_RF_CAL_FULL`、前置 `PM_LOCK`、收紧 `TCP_WND=8192` 匹配 `RECVMBOX=32(24)`、并将 `OTA_CHUNK_BYTES` 改为 `4096` 单扇区写入。
- [x] **Phase 4 · 社区食物 & 小游戏商店三类统一接入（`v1.4.0`，已通过 Codex 6.2 Sol 终审 `PASS`）**：
  - 「社区商店」改为**单套数据驱动引擎（`STORE_CATS`）**与底部**同一个数据源配置**（GitHub / 本地 Forgejo / 统一 `registry.json`），零重复配源即可一键浏览、直装自动识别、409 覆盖确认并安装三类插件（`esp32-mochibit-pet` / `esp32-mochibit-food` / `esp32-mochibit-game`），仅增加 ~7.5 KB Flash（ST7789 4 MiB 无 PSRAM 版仍剩余 27% / 421 KB）；
  - 前端 `fetchDual` 内置 IEEE CRC32（`.mfd`/`.mgm`）+ 可选 `SHA-256` 校验与 `isHttpUrl()` 强约束，损坏 CDN 自动回退 raw 源且绝不向外部商店泄露 `X-Mochi-Token`；C++ `LittleFsPetStore::write_food/write_game` 补齐 `io_mutex_` 下落盘存在性原子检查（含孤儿文件 `409` 保护）；
  - `tools/pet_registry_indexer.py` 扩展 `--kind {pet,food,game,all}` 统一校验与索引（与门户共享 1 MiB 大小契约，自动 compact），同步升级 `.github/workflows/update-pet-registry.yml` 为 `--kind all`，并新增示例食物包 `examples/foods/ramen.mfd`。
- [x] **v1.4.2–v1.4.5 体验打磨、说明书与发版工程化**：
  - **`v1.4.2`**：`/api/{pets,foods,games}` 返回整包 IEEE `crc32` 指纹，社区商店自动检测已装插件「有新版本 / 已是最新」；
  - **`v1.4.3`**：`CATCH` 升级为左右半屏触控 + 5 车道吃豆人循环穿越；门户缺失宠物黄色横幅新增「去商店找原宠物安装 →」（精确匹配置顶标 `原存档匹配`）与「永久切回 MOCHI」双直达按钮；
  - **`v1.4.4`**：合入「掌上像素硬件伴侣」管理门户 UI 全面升级（`+3,856 B` Flash，390px E2E 零溢出，详见 [docs/portal-ui-redesign-report.md](./portal-ui-redesign-report.md)）；
  - **`v1.4.5`**：门户内置官方 GitHub Pages OTA 默认源（`https://m0eak.github.io/ESP32-MochiBit/ota/latest.json`）与一键恢复默认，并完成公开发布脱敏；
  - **文档与自动化**：落地 GPLv3 `LICENSE`、单源驱动 8 页交互/静态说明书（[docs/user-manual.md](./user-manual.md) + `docs/manual/` + `tools/update_manual_assets.py`）、创作者 Skill（`.agents/skills/mochibit-creator/SKILL.md`）、`tools/release_version.py` 以及 `.github/workflows/ci-tests.yml` 与 `release-ota.yml` 自动打 Tag / 双板发版 / Pages 部署。
- [ ] **公网发版后实测与可选加固**：
  - **OTA 清单 Ed25519 纯软件签名校验（可选公网发版加固，详规见 [docs/ota-design.md](./ota-design.md)）**：GitHub Actions 发版时用私有签名密钥（GitHub Secrets）对 `latest.json`（含版本号、板型与固件 SHA-256）生成 64 字节 Ed25519 签章；固件仅内置 32 字节公钥做纯软件验签（**绝不烧录任何硬件 eFuse，100% 可逆**，并保留离线手动选择 `.bin` 刷入以兼容 DIY 玩家自编译），防止公网镜像或中间人同时掉包清单与固件；
  - 公开 GitHub 仓库后实测 GitHub Release + GitHub Pages 公网 OTA（含 CORS），并接入联网自动 `esp_sntp` 校时。
- [x] **Codex 6.2 防御性 OTA 加固（第一批 + 第二批已全部落地并通过复审）**：
  - [x] **待确认首启保护（P1）**：`PENDING_VERIFY` 首启自检完成前禁止 `nvs_flash_erase()` 与 LittleFS `format_if_mount_failed`；独立 `esp_timer` 10s 回滚看门狗 + 原子 CAS 状态机 + 连续 3 帧干净 DMA 刷新确认。
  - [x] **OTA 会话 PIN 授权（P0）**：开启门户时生成随机 4 位会话 PIN 并仅在手表屏幕显示（`PIN:XXXX`），浏览器用 `POST /api/auth/unlock` 换取 `X-Mochi-Token` 会话令牌后，`POST /api/ota` 强制校验该令牌（恒定时间比对 + 连续错误 5 次会话锁定 429）。
  - [x] **HTTP 提前拒收与切槽健壮性（P1）**：400/403/409/429 提前拒收统一返回 `ESP_FAIL` 立即关连接；切槽成功后先排程有界重启再发响应；前端 `fetchJsonWithTimeout` 覆盖响应体读取，100% 上传后断网自动 35s 轮询核对新槽位与版本。
  - [x] **暂停 ACK 代数编号与并发写拦截（P1）**：`ota_pause_req`/`ota_paused_ack` 绑定递增代数并确认 `save_now()` 返回值；OTA 期间统一 409 拦截并发写，暂停后台 STA 重连并在退回空闲后自动恢复；开关热点统一移出 `app_mutex` 消除死锁。
  - [x] **PM 锁、HT20 锁频、小包防丢包与弱网可观测性（P1/P2）**：`pm_no_sleep_lock_` 与 `pm_cpu_max_lock_` 独立记账；固定 `WIFI_BW_HT20`、`CONFIG_LWIP_TCP_MSS=536`、`CONFIG_LWIP_L2_TO_L3_COPY=y`、`64` 动态 RX 缓冲、`15 dBm` TX 限功与前端 25s 校验看门狗（彻底根治大包丢包悬崖，真机全包长 `56B~1400B` 0% 丢包）；鉴权后的 `GET /api/auth/status` 上报实时 RSSI 与内部剩余堆内存，门户响应统一带 `Cache-Control: no-store`；新增 `GET /api/wifi/scan` 扫描附近 2.4GHz Wi-Fi。
  - [x] **清单流式校验与 CI 打包加固（P1/P2）**：前端校验 `schema_version`、`chip_id`、`size`、URL 协议及流式下载字节上限；`pack_ota_release.py` 单次读盘内存直写 + 原子替换消除 TOCTOU 并新增 `--expected-board/--expected-version/--max-size`；CI 校验矩阵完整性与防误发布旧版降级。

#### P2 · 玩法与互动丰富度
- [x] **社区小游戏扩展框架（Phase 3A + 3B 已落地）**：已完成 `IMiniGame` 宿主解耦、`MochiVM` v1 沙盒（C++ & JS 逐帧同构）、`tools/mgm_compiler.py` 与示范 `.mgm` 小游戏 `CATCH`，支持通过门户免刷固件热装/卸载；后续可按社区反馈接入 GitHub Topic 商店一键拉取 `.mfd` / `.mgm` 插件
- [ ] **朋友串门互动**：白天随机触发已安装宠物或 NPC 好友来敲门串门，点击一起冒爱心开心连跳、送小礼物；进阶可用 ESP-NOW / BLE 广播实现两台实体设备碰一碰串门

---

## 二、已实现的 HAL 与机内 HTTP API 契约

### 1. HAL 核心扩展接口（[hal/hal_interface.hpp](../hal/hal_interface.hpp)）
- **显示与输入**：`display_geometry()`、`supports_band_streaming()` / `acquire_band_buffer()` / `flush_band()`、`set_display_power(bool)`、`set_display_brightness(percent)`、触控与三键导航（`NavLeft / NavRight / NavOk / NavBack`）
- **时钟与单调计时**：`now()`、`monotonic_us()`、`set_clock()`、`set_tz_offset()`、`sync_fallback_epoch()`
- **音频**：`push_audio_pcm()`、`set_audio_volume(percent)`
- **持久化插件库（宠物 / 食物 / 小游戏）**：`has_pet_store()`、`pet_store_health()`、`pet_store_format()`、`pet_store_post_ota_confirm()`、`pet_store_usage()`、`pet_store_scan()`、`pet_store_{list,read,write,delete}`、低 RAM 流式读写 `pet_store_stream_*`，以及对应的 `food_store_*` 与 `game_store_*`
- **Wi-Fi 门户**：`set_wifi_portal(bool)`、`wifi_portal_info()`

### 2. 机内 HTTP API（[firmware/components/mochi_esp_common/src/wifi_portal.cpp](../firmware/components/mochi_esp_common/src/wifi_portal.cpp)）

| 方法与路径 | 说明 | 请求体 / 返回 |
| :--- | :--- | :--- |
| `GET /` | 返回内置管理页（4 位 PIN 解锁门禁 + 4 个一级 Tab「本机管理 / 社区商店 / 系统维护 / Wi-Fi」，页内二级胶囊「宠物 / 食物 / 小游戏」「固件升级 (OTA) / 存档备份 (.msav)」） | `text/html; charset=utf-8` |
| `POST /api/auth/unlock` | 使用手表屏幕 4 位会话 PIN 换取短期会话令牌 `X-Mochi-Token`（连续输错 5 次锁定 `429`） | JSON：`{"pin":"1234"}` → `{"ok":true,"token":"..."}` |
| `GET /api/auth/status` | 已鉴权会话的实时状态：RSSI、内部剩余堆、存储健康、OTA 忙与 `PENDING_VERIFY` 标记（需 `X-Mochi-Token`） | JSON：`{"ok":true,"authenticated":true,"rssi":...,"storage_ok":...,"storage_needs_format":...,"ota_busy":...,"pending_verify":...,"free_internal_heap":...}` |
| `GET /api/info` | 公开只读设备信息（不含敏感网络字段）：板型 ID、固件版本、运行/目标槽位、OTA 槽容量上限、芯片 ID、OTA 忙标记、鉴权与存储健康标志 | JSON：`{board_id, version, running_slot, next_slot, ota_max_bytes, chip_id, ota_busy, auth_required, pin_locked, storage_ok, storage_needs_format}`（`Cache-Control: no-store`） |
| `GET /api/save` | 导出当前最新内存养成存档（`.msav` v1 92 字节 TLV 容器，含 CRC32，不含 Wi-Fi 密码与 PIN；需 `X-Mochi-Token`） | `200 application/octet-stream`（`mochibit_save.msav`，`Cache-Control: no-store`） / `409`（OTA 中） |
| `POST /api/save` | 导入并恢复 `.msav` 存档（需 `X-Mochi-Token`；校验长度/魔数/版本/CRC32/字段边界；Commit-Before-Mutate 原子写 NVS + 对齐时区与昼夜睡眠 + 缺失物种保留 `desired_species_id_` 并以 `mochi` 替身渲染） | `200 {"ok":true,"species":"...","desired_species":"...","fallback_species":false,"generation":N,"stage":S}` / `400` / `401` / `408` / `409` / `411` / `500` |
| `POST /api/ota[?sha256=<64-hex>]` | 接收完整 `*_app.bin`（`Content-Length` 与 `X-Mochi-Token` 必填），擦写前校验魔数/`chip_id`/`esp_app_desc_t`/`MochiBoardDesc`，以 **4 KiB 单扇区**顺序写空闲 OTA 槽 + 硬件 SHA-256 + `esp_image_verify()` 后自动重启 | `200 {"ok":true,"rebooting":true,"next_slot":"...","bytes":N}` / `400` / `401` / `408` / `409` / `411` / `500` |
| `GET /api/pets` | 列出内置 + LittleFS 已安装宠物（含 `crc32` 指纹）、当前活跃/期望物种、存储健康及分区已用/总字节数 | JSON：`{active, desired_id, missing_species, storage_ok, storage_needs_format, used_bytes, total_bytes, pets:[{...,crc32},...]}` |
| `PUT /api/pets/{id}?name=CORGI[&overwrite=1]` | 流式上传并热安装 `.tspr` 二进制（`<= 36,940 B`）；重名未确认返回 `409 {exists:true}`；活跃/恢复物种在 `rename()` 前预解码并零堆发布 | `200 {"ok":true,"id":"...","auto_restored":...}` / `400` / `409` / `507` |
| `POST /api/pets/{id}/select` | 切换当前宠物（免重启，写入 NVS 并清除缺失标记） | `200 {"ok":true,"active":"...","desired_id":"..."}` |
| `DELETE /api/pets/{id}` | 删除外部宠物包（拒绝删除内置保底 `mochi`） | `200 {"ok":true,"active":"...","desired_id":"..."}` / `403` |
| `POST /api/storage/format` | 仅在 LittleFS 损坏（`NeedsFormat`）时供用户二次确认格式化重建 `/pets` 分区（需 `X-Mochi-Token`） | `200 OK` / `409` |
| `GET/PUT/DELETE /api/foods[/{id}]` | 查询（含整包 `crc32` 指纹）、热安装（`<= 2 KiB` `.mfd` v1）或删除外部食物插件（保留 4 种内置食物不可删） | JSON / 原始 `.mfd` 字节 |
| `GET/PUT/DELETE /api/games[/{id}]` | 查询（含 `crc32` 指纹及熔断 `faulted`/`fault_reason`）、热安装（`<= 8 KiB` `.mgm` v1 零堆静态校验）或删除外部小游戏插件（保留内置 `guess_lr` 不可删） | JSON / 原始 `.mgm` 字节 |
| `POST /api/time` | 手机打开门户页时自动静默校时与同步时区（调用 `rebase_clock_cursor`；仅当 `tz_changed && !is_ota_pending_verify()` 时写 NVS `SaveRecord`） | JSON：`{"epoch_sec": ..., "tz_offset_min": 480}` |
| `GET /api/wifi` | 查询当前 AP/APSTA 模式、已保存 SSID、局域网 IP 与实时 RSSI | JSON：`{mode, sta_connected, sta_connecting, saved_ssid, sta_ip, ap_ip, rssi}` |
| `GET /api/wifi/scan` | 主动扫描附近 2.4GHz Wi-Fi（按 RSSI 排序去重，最多 15 条；OTA 或连接中返回 409） | JSON：`{networks:[{ssid, rssi, ch, open}, ...]}` |
| `POST /api/wifi` | 保存家里 2.4GHz Wi-Fi（支持满 32B SSID / 64B 密码）并后台连接 | JSON：`{"ssid": "...", "password": "..."}`；驱动或 NVS 失败返回 `500` |
| `DELETE /api/wifi` | 清除 NVS 中保存的家里 Wi-Fi 并切回纯 SoftAP `MOCHI-AP` 模式 | `200 OK` / `500` |
