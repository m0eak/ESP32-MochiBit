# ESP32-MochiBit 零服务器 Web OTA 架构设计（第 1 轮实施规范）

> 本文档结合 ESP-IDF v5.5.5 源码与 Codex `gpt-6.2-sol` 工程评审定稿，用于指导**第 1 轮（Waveshare 2.16" 零服务器 Web OTA）**实现，并在第 2 轮多板拆分时原样迁入 `components/mochi_esp_common/` 复用。
>
> **当前状态（v1.4.5）**：第 1 轮与第 2 轮均已落地——OTA 校验与刷写逻辑现位于 `firmware/components/mochi_esp_common/src/ota_updater.cpp`，门户与 `/api/ota` 路由同在该组件内（门户默认已内置官方更新源 `https://m0eak.github.io/ESP32-MochiBit/ota/latest.json` 并提供恢复默认按钮；注：`ota_updater.cpp` 中旧版 `OtaUpdater::handle_get_info` 已不再挂载，门户统一使用 `wifi_portal.cpp` 的 `/api/info`）；局域网真机 `ota_0 → ota_1 → ota_0` 切槽、存档 / Wi-Fi / 宠物保留与 `full.bin` / 错板 / 畸形 `?sha256` 拦截均已实测通过，仅公网 GitHub Pages CORS 源待正式发版验证。本文保留为**协议与校验规则的权威规范**。
>
> *（注：下文「固件升级 Tab」现为一级 Tab「系统维护」下的二级胶囊「固件升级 (OTA)」；「PIN 会话登录」指通过 `/api/auth/unlock` 换取 `X-Mochi-Token` 会话令牌。）*

---

## 一、哪些更新走 OTA，哪些必须 USB 线刷？

| 更新类型 | 涉及 Flash 分区（16M / 8M / 4M） | 方式 | 存档 (`nvs`) 与插件 (`pets`) |
| :--- | :--- | :--- | :---: |
| 新增 / 替换 / 删除外部插件（`.tspr`/`.mfd`/`.mgm`） | `pets` LittleFS（`0x620000` / `0x420000` / `0x320000`） | 手机门户 / 社区商店热更新（免 OTA） | 100% 保留 |
| 玩法、动画、小游戏引擎、音效、驱动、门户网页、Bug 修复 | `ota_0 / ota_1`（`*_app.bin`） | **空中 Web OTA**（双槽互切 + 自动回滚） | **100% 保留** |
| 首次从其他固件转入 / 修改 `partitions.csv` / 修改 Bootloader | `0x0 ~ 0x19000`（4M 为 `0x0 ~ 0x00F000`） | **必须 USB 线刷 `*_full.bin` 到 `0x0`** | 会清 `nvs` |
| 严重异常无法进门户（救砖） | 视情况 | **按住 `GPIO0 / BOOT` 进 ROM 线刷** | 刷 `0x20000`+清 `otadata` 可保留 |

---

## 二、零服务器分发链路（GitHub Release + GitHub Pages）

不部署任何自建后端服务器，也不在 ESP32 上跑公网 HTTPS/TLS（避免消耗 40~60 KiB 片内 RAM 及国内直连超时），由**手机浏览器承担下载与桥接**：

### 1. 主路径（局域网一键在线 OTA）
1. **GitHub Actions 发版**：每次打 Tag 发布 Release 时，基于同一份构建产物生成带版本号的文件名（如 `waveshare_s3_amoled_216_v1.2.0_app.bin`），计算整包 `sha256` 与 `size`，校验 BIN 内板型描述符后，同步部署 `latest.json` 与 `*_app.bin` 到 **GitHub Pages**（保留近期旧版 BIN 避免缓存清单 404）；
2. **手机在手表管理页发起检查**：手表与手机连同一家里 Wi-Fi（APSTA 模式），手机访问 `http://<sta_ip>/` → 页面向 `https://m0eak.github.io/ESP32-MochiBit/ota/latest.json` 发起无凭据普通 `GET`（局域网 HTTP → 公网 HTTPS，不触发 Mixed Content，也不触发 Chrome PNA/LNA）；
3. **下载与上传规则（关键约束）**：
   - 上线前必须拿真实 GitHub Pages URL 以真实 `Origin: http://<sta_ip>` 实测验证返回 `Access-Control-Allow-Origin: *`（若受限则切换至已验通 CORS 的静态源，离线路径不受影响）；
   - 浏览器先将 `*_app.bin` 完整下载为 `Blob`（已知精确字节长度），再以 `Blob` 作为 `POST /api/ota` 请求体发送，确保携带 `Content-Length`（**严禁**将 `response.body` 作为流式请求体传给 `fetch()`——Chromium 不支持 HTTP/1.x 流式请求体，ESP-IDF `esp_http_server` 也不支持 chunked 请求体）；
   - 因 `http://<sta_ip>/` 属非安全上下文，浏览器通常无 `crypto.subtle.digest()`：设备端在接收写入过程中用硬件 SHA-256 边写边算并与请求参数 `sha256` 比对（前端也可内置轻量纯 JS SHA-256 做预检）。

### 2. 兜底路径（离线 / 纯 `MOCHI-AP` 本地上传 OTA）
- 管理页「系统维护 → 固件升级 (OTA)」胶囊同屏提供 `<input type="file" accept=".bin">`，玩家在任意渠道（如 GitHub Release）把 `*_app.bin` 下载到手机后，哪怕在户外连纯离线 `MOCHI-AP`（`http://192.168.4.1/`）也可直接选文件通过同一个 `POST /api/ota` 升级。

### 3. `latest.json` 清单格式（v1）

```json
{
  "schema_version": 1,
  "generated_at": "2026-12-25T00:00:00Z",
  "boards": {
    "waveshare_s3_amoled_216": {
      "version": "1.4.5",
      "chip_id": 9,
      "size": 1265792,
      "sha256": "<64-hex-sha256-of-app-bin>",
      "url": "https://m0eak.github.io/ESP32-MochiBit/ota/waveshare_s3_amoled_216_v1.4.5_app.bin",
      "release_url": "https://github.com/m0eak/ESP32-MochiBit/releases/tag/v1.4.5",
      "notes": "v1.4.5 内置官方 GitHub Pages OTA 更新源与公开发布准备"
    }
  }
}
```
*(说明：`chip_id` 为整数必填字段，ESP32-S3 为 `9`，打包器 `tools/pack_ota_release.py` 与门户前端均强校验其与本机 `otaInfo.chip_id` 一致，缺失或不匹配会直接拒收。)*

---

## 三、设备端防刷错板与防误选 `full.bin` 强校验

以下校验在 **擦写任何 Flash 扇区之前** 由 ESP32 端强制执行，在线与离线两条路径共用，改文件名无法绕过：

1. **长度与槽位校验**：`0 < Content-Length <= next_update_partition->size`（216 板为 `3 MiB`）；
2. **ESP-IDF 镜像头与 `full.bin` 拦截**（先读齐首 `>= 0x160` 字节）：
   - 文件偏移 `0x00`：`esp_image_header_t.magic == 0xE9`；
   - 文件偏移 `0x0C`：`chip_id == 本机芯片 ID`（ESP32-S3 为 `9`）；
   - 文件偏移 `0x20`：`esp_app_desc_t.magic_word == 0xABCD5432`（`full.bin` 在 `0x20` 处为 bootloader 段内容 `0x50`，会在此直接拦截！）；
3. **跨板防刷错：`.rodata_custom_desc` 板型描述符（文件偏移 `0x120`）**：
   - 在固件中定义放置于 `.rodata_custom_desc` 段（紧跟 `esp_app_desc_t`，由链接器 `-u` 保留符号）的固定结构：
     ```cpp
     struct MochiBoardDesc {
         uint32_t magic;        // 0x4D4F4348 ("MOCH")
         uint16_t format_ver;   // 1
         uint16_t reserved;     // 0
         char board_id[32];     // 例如 "waveshare_s3_amoled_216"
     };
     ```
   - 设备端读取首段偏移 `0x120` 处的 `MochiBoardDesc`，严格要求 `magic == 0x4D4F4348`、`format_ver == 1` 且 `board_id` 与本机编译期 `MOCHI_BOARD_ID` 完全一致；缺少该描述符或板型不匹配的包一律返回 `400 Bad Request` 拒收；
   - 构建时显式通过 `PROJECT_VER` 注入发布版本号（避免 `app_desc.version` 停留在默认值 `1`）。
4. **整包完整性校验**：
   - 若请求带 `?sha256=<64-hex>`（在线路径必带），设备边收边算硬件 SHA-256，写完后先核对一致再允许切槽；
   - 调用 `esp_ota_end()` 校验 ESP-IDF 镜像完整性与内部附加 SHA-256（注意：`app_desc.app_elf_sha256` 对应 ELF，不用于比对下载的 `.bin`）。
5. **公网上线前规划：Ed25519 纯软件清单签名校验（可选）**：
   - **定位**：个人局域网 DIY 开发阶段暂不启用；待公开发布至 GitHub 且面向外部玩家提供官方在线 OTA 源时，可按需在 `latest.json`（或其独立 `.sig` 文件）中增加 64 字节 Ed25519 签章，私钥仅存于离线/GitHub Actions Secrets，固件内仅编译 32 字节公钥做纯软件验签（约 4 KB Flash 开销）。
   - **防篡改边界**：在 SHA-256 防传输损坏的基础上，进一步防止公网镜像/CDN 或中间人同时掉包 `latest.json` 与 `.bin`；若校验失败，在线 OTA 拒绝升级。
   - **DIY 友好原则**：**绝不启用任何不可逆硬件 Secure Boot / Flash Encryption eFuse**，100% 可逆；保留本地离线上传 `*_app.bin`（经 PIN 会话登录 + 二次确认）通道，玩家随时可刷入自己编译的固件。

---

## 四、Flash 写入、渲染协调与回滚机制

1. **写入模式**：使用 `esp_ota_begin(update_part, OTA_WITH_SEQUENTIAL_WRITES, &handle)`，以 **4 KiB 分块** 循环收包并 `esp_ota_write()`，按需擦除扇区，避免启动阶段一次性擦除 3 MiB 导致 HTTP 超时；
2. **渲染暂停与互斥**：
   - OTA 开始前在主循环帧边界暂停 `app.tick()`（先将脏存档 `save_now()` 落盘，随后释放 `app_mutex`，**绝不**跨整个 OTA 传输持有 `app_mutex`），并延后关闭 Wi-Fi 门户；
   - 失败或断连时立即 `esp_ota_abort()`、保留原启动槽位并恢复主循环；
   - 只有 `esp_ota_end()` 与 `esp_ota_set_boot_partition()` 全部返回 `ESP_OK` 后才排程有界延时重启 `schedule_delayed_reboot(1200)`（1200 ms，保证 HTTP 响应完整发回手机）并向浏览器返回 `200 OK`；
3. **并发保护**：门户用独立原子状态机覆盖 `Idle / Receiving / Rebooting`，前端上传期间停止轮询与禁用重复提交，后端在非 `Idle` 时直接返回 `409 Conflict`；收包设置单次无进展超时与整次上传截止时间；
4. **启动回滚确认点**：在 `firmware/components/mochi_esp_common/src/mochi_app_main.cpp` 中由 **10 秒独立 `esp_timer` 看门狗 + `VerifyState` 原子 CAS 状态机** 协调，需满足 **连续 3 帧干净 DMA 刷新（`clean_frames >= 3`）且未超过 9.5 s 截止边界** 后才调用 `esp_ota_mark_app_valid_cancel_rollback()` 并检查返回值；若新固件在确认前崩溃或卡死复位，Bootloader（已启用 `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y`）自动将新槽标为 `ABORTED` 并回退旧槽。

---

## 五、OTA 切到 `ota_1` 后的 USB 保留存档恢复法

一旦设备通过 OTA 切换到了 `ota_1` 槽运行，若后续通过 USB 线刷只向 `0x20000`（`ota_0`）写入 `app.bin`（包括 `idf.py app-flash`），`otadata`（16/8 MiB 为 `0x19000`，4 MiB 为 `0x00F000`）仍指向 `ota_1`，重启后依然会运行 `ota_1` 的旧程序。

**100% 保留存档（`nvs`）与外置插件（`pets`）的 USB 恢复方法**：
- **命令行（ESP-IDF）**：
  ```bash
  idf.py -C firmware -B firmware/build_<board> -p <PORT> app-flash
  idf.py -C firmware -B firmware/build_<board> -p <PORT> erase-otadata
  ```
- **浏览器 WebSerial（`esptool-js`）**：同时添加两行（**绝不勾选 `Erase all`**）：
  1. `0x19000`（4 MiB 板为 `0x00F000`）→ `ota_data_initial.bin`（8 KiB 空白 `otadata`，重置启动槽回 `ota_0`）
  2. `0x20000` → Release 产物 `waveshare_s3_amoled_216_v<VER>_app.bin`（或本地构建输出 `firmware/build_<board>/esp32_mochibit.bin`）

---

## 六、机内 OTA HTTP API 契约

| 方法与路径 | 说明 | 返回 |
| :--- | :--- | :--- |
| `GET /api/info` | 公开只读设备信息：板型 ID、当前固件版本、运行槽与目标槽（`ota_0`/`ota_1`）、OTA 槽容量上限、芯片 ID、OTA 忙标记、鉴权与存储健康标志（不含 RSSI / 堆内存等动态网络信息） | JSON：`{board_id, version, running_slot, next_slot, ota_max_bytes, chip_id, ota_busy, auth_required, pin_locked, storage_ok, storage_needs_format}`（`Cache-Control: no-store`） |
| `GET /api/auth/status` | 需 `X-Mochi-Token`；返回实时 RSSI、内部剩余堆、存储健康、OTA 忙与 `PENDING_VERIFY` 标记，供升空前体检与断线重连轮询 | JSON：`{ok, authenticated, rssi, storage_ok, storage_needs_format, ota_busy, pending_verify, free_internal_heap}` |
| `POST /api/ota[?sha256=<64-hex>]` | Body 为完整 `*_app.bin`（需 `X-Mochi-Token` 与 `Content-Length`）；先验魔数/芯片/描述符/板型再顺序写入空闲 OTA 槽 | `200 {"ok":true,"rebooting":true,"next_slot":"...","bytes":N}` / `400` / `401` / `408` / `409` / `411` / `500` |

---

## 七、两轮拆分实施与真机验收清单

### 第 1 轮：Waveshare 2.16" 零服务器 Web OTA（✅ 局域网闭环已完成）
- [x] 将 OTA 校验与刷写逻辑封装为独立模块（`ota_updater.cpp`，不依赖 `Waveshare216Platform`），仅通过回调暂停/恢复主循环与查询板型信息；
- [x] `ota_0 → ota_1 → ota_0` 连续双槽往返升级，确认 `nvs` 存档与 `pets` 插件 100% 保留；
- [x] 误传 `full.bin`、其他板型 BIN、篡改单字节（SHA-256 错）和中途断开 Wi-Fi，全部拒收且旧槽完好；
- [x] 10s 看门狗 + 3 帧干净 DMA 刷新 CAS 确认与 `PENDING_VERIFY` 写保护落地；
- [ ] 公网 GitHub Pages URL 的 HTTP Origin CORS 实测（待正式发布公网仓库后验收）。

### 第 2 轮：多开发板目录拆分（✅ 已完成）
- [x] 将门户与 OTA 模块迁入 `components/mochi_esp_common/`，零协议破坏；
- [x] 落地 `PetRegistry` active 按需加载与 HTTP 2 KiB 流式写 `.tmp`（支持 4 MiB 无 PSRAM 板）；
- [x] 新增 `4 / 8 / 16 MiB` 分区模板，跑通 `waveshare_s3_amoled_216` 与 `esp32s3_st7789_240_3btn` 双板干净构建并扩展 `.github/workflows/release-ota.yml` 多板发布矩阵。
