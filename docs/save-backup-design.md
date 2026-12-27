# ESP32-MochiBit 存档导出 / 导入设计方案（`.msav` 版本化容器）

> 状态：**已实现并上线（v1.3 起）**：`core/engine/save_backup.hpp` 编解码、`TamagotchiApp::export_save_msav / import_save_msav`、门户 `GET/POST /api/save` 与「系统维护 → 存档备份 (.msav)」胶囊均已落地；本文档转为**实现说明 + 格式权威规范**。
> 适用范围：全板型通用（`mochi_core` + `mochi_esp_common`），兼容 4 / 8 / 16 MiB 分区表与浏览器 1:1 模拟器。

---

## 一、设计目标与安全边界

1. **零敏感信息泄露**：导出文件仅包含养成进度、外观与音量/亮度/时区设置，**绝不包含**家里 Wi-Fi SSID/密码、设备会话 PIN 或 OTA 槽信息。
2. **版本化 & 跨架构可扩展**：不直接 `memcpy` 裸 C++ 结构体（避免 Xtensa / RISC-V / x86 padding 差异及未来加字段卡死），采用**显式小端序 + 容器版本号 + TLV 分段**格式 `.msav`，版本演进与机内 NVS `SaveRecord`（当前 v5）完全解耦。
3. **跨机 / 换板 / 重刷无损迁移**：
   - 换新开发板或刷写 `0x0 full.bin` 清 NVS 前可一键备份，刷完一键恢复；
   - 跨机恢复时若原外置宠物包尚未安装，自动回退内置 `mochi` 并明确提示，绝不崩溃；
   - 恢复旧备份时自动对齐当前时钟并按**导入后的新时区**重算昼夜睡眠，防止离线时间差把刚恢复的宠物瞬间饿死/老死。
4. **安全模型与边界说明**：
   - 门户工作在局域网 / WPA2-PSK SoftAP（`MOCHI<PIN>`）的明文 HTTP 下；复用手表屏幕 **4 位会话 PIN**（通过 `POST /api/auth/unlock` 换取 `X-Mochi-Token` 会话令牌，连续输错 5 次锁定 `429`）的定位是**防止局域网误操作/误覆盖**（与 Web OTA 同级），而非抵御同网段主动抓包攻击；
   - `GET /api/save` **同样必须携带会话令牌 `X-Mochi-Token`**（`handle_get_save()` 入口先执行 `verify_session_token()`），未解锁的连接无法导出；文件本身不含任何凭据；
   - `ota_busy_` 或 `is_ota_pending_verify()` 首启未确认期间禁止导入（返回 `409`）。

---

## 二、`.msav` 版本化容器格式（v1）

### 1. 文件头（固定 16 字节，显式 Little-Endian）

| 偏移 | 类型 | 字段 | 说明 |
| :---: | :---: | :--- | :--- |
| `0..3` | `char[4]` | `magic` | 固定 `"MSAV"` (`0x4D 0x53 0x41 0x56`) |
| `4..5` | `uint16` | `container_version` | 容器版本，当前为 `1`（未知高版本直接拒收） |
| `6..7` | `uint16` | `flags` | 保留位，v1 必须为 `0`（非 0 直接拒收） |
| `8..11` | `uint32` | `payload_len` | 后续 TLV 负载总字节数（上限 `MSAV_MAX_PAYLOAD = 4096`） |
| `12..15` | `uint32` | `crc32` | IEEE CRC32，**精确覆盖 `bytes[0..11]` 拼接 `bytes[16 .. 16 + payload_len)`**（跳过 `12..15` 自身） |

- 总长度严格满足 `total_len == 16 + payload_len`，且 `16 <= total_len <= 4112`。

### 2. TLV 负载分段（面向未来无限扩展）

负载区由若干连续 Chunk 组成，每个 Chunk 头固定 **8 字节**：

| 偏移 | 类型 | 字段 | 说明 |
| :---: | :---: | :--- | :--- |
| `0..1` | `uint16` | `chunk_type` | 分段类型 ID；**最高位 `0x8000` 为“必需位”**：`0` 表示可选扩展（老固件不认识可安全跳过，但再次导出时**不会保留**未知分段），`1` 表示必须识别（不认识或其 `schema_ver` 不受支持则拒绝导入） |
| `2..3` | `uint16` | `schema_ver` | 该分段的字段 schema 版本（独立于机内 NVS `SAVE_VERSION`） |
| `4..7` | `uint32` | `chunk_len` | 该分段数据字节数（严格校验 `offset + 8 + chunk_len <= total_len`，无整数溢出） |
| `8..` | `uint8[]` | `data` | 显式小端序序列化数据 |

#### 当前已定义分段：`0x8001` = `CORE`（必需分段，`schema_ver = 1`）

固定 **68 字节**，按字段显式小端编解码（与机内 `SaveRecord` 物理布局解耦）：

| 偏移 | 类型 | 字段 | 校验范围 |
| :---: | :---: | :--- | :--- |
| `0` | `uint8` | `theme_id` | `0..2` |
| `1` | `uint8` | `brightness` | `1..5` |
| `2` | `uint8` | `volume` | `0..4` |
| `3` | `uint8` | `lifecycle_mode` | `0..1` (`Cozy` / `Hardcore`) |
| `4` | `uint8` | `setup_done` | `0..1` |
| `5` | `uint8` | `reserved0` | 必须为 `0` |
| `6..7` | `int16` | `tz_offset_min` | `-720..840`（接受任意整分钟偏移，与现行 NVS 校验一致） |
| `8..9` | `uint16` | `generation` | `>= 1` |
| `10..11` | `uint16` | `graduated_count` | 任意 `uint16` |
| `12..13` | `uint16` | `angel_count` | 任意 `uint16` |
| `14..29` | `char[16]` | `species_id` | NUL 结尾，允许 `"mochi"` 或合法宠物 ID（`^[a-z0-9_-]{1,15}$`），尾部填充须为 `\0` |
| `30` | `uint8` | `hunger` | `0..100` |
| `31` | `uint8` | `happiness` | `0..100` |
| `32` | `uint8` | `hygiene` | `0..100` |
| `33` | `uint8` | `energy` | `0..100` |
| `34` | `uint8` | `health` | `0..100` |
| `35` | `uint8` | `poop_count` | `0..4` |
| `36` | `uint8` | `stage` | `0..4` (`Egg..Angel`) |
| `37` | `uint8` | `sleeping` | `0..1` |
| `38` | `uint8` | `sick` | `0..1` |
| `39` | `uint8` | `care_mistakes` | 任意 `uint8` |
| `40` | `uint8` | `branch` | `0..3` (`None..Chill`) |
| `41..43` | `uint8[3]` | `reserved1` | 必须为 `0` |
| `44..47` | `uint32` | `age_sec` | 任意 `uint32` |
| `48..51` | `uint32` | `total_steps` | 任意 `uint32` |
| `52..59` | `uint64` | `last_tick_epoch` | 导出时的时间戳（导入默认对齐当前设备时钟；JS 侧用 `BigInt` / 双 `u32` 精确编解码） |
| `60..63` | `uint32` | `rng_state` | 若为 `0` 导入时兜底为 `0x54414D41u` |
| `64..67` | `uint32` | `exported_at_epoch` | 导出时设备 UTC 时间戳（信息字段） |

- **v1 完整文件大小**：`16 (Header) + 8 (Chunk Header) + 68 (CORE) = 92 字节`。
- **未来演进约定**：
  - 新增独立子系统（如毕业相册 `0x0002`、金币/背包 `0x0003`、新设置项 `0x0004`）：追加可选 TLV Chunk（最高位 `0`），老固件跳过不影响还原 `CORE`，新固件读老文件为缺失模块填默认值；
  - 若 `CORE` 本身升级到 `schema_ver = 2`：解析器同时保留 `schema_ver == 1` 与 `2` 两个分支，拒绝未知更高版本。

---

## 三、核心层导入 / 导出语义（Commit-Before-Mutate 原子提交）

新增纯 C++ 无平台依赖模块 [core/engine/save_backup.hpp](../core/engine/save_backup.hpp) 及 `TamagotchiApp` 两个方法：

### 1. 导出：`bool export_save_msav(uint8_t* dst, size_t cap, size_t& out_len) const`
- 直接从当前内存权威状态构造 `.msav`（包含最新步数、饥饿、主题、亮度、音量、当前宠物 ID），**不擦写 NVS**（零 Flash 磨损，不改变 `scene_`、动画或 `save_seq_`）。

### 2. 导入：`SaveImportResult import_save_msav(const uint8_t* data, size_t len)`
采用 **先构造候选记录落盘、成功后再发布到内存与外设（Commit-Before-Mutate）**，彻底消除“半写脏状态”和“脆弱的内存回滚”问题：

1. **离锁纯函数解码与严格校验**：`decode_save_msav(data, len, parsed)` 检查魔数、版本、flags、总长、CRC32、且存在唯一合法 `CORE`（`schema_ver == 1`）、无未知必需分段、全部字段值域合法。
2. **解析候选物种（不修改当前激活宠物）**：
   - 先只读查询 `pets_` 是否包含 `parsed.species_id`；若存在则目标物种为 `parsed.species_id`，否则回退 `"mochi"` 并标记 `fallback_species = true`；
   - 若目标为外置按需加载宠物，可先尝试验证/加载（失败则降级 `"mochi"` 且 `fallback_species = true`），**在 NVS 落盘前不改变正在运行的状态**。
3. **计算目标时钟游标与昼夜睡眠（使用导入后的新时区！）**：
   - 读取当前设备 UTC：`now_epoch = platform_.now().epoch_sec`；
   - 将候选 `pet.last_tick_epoch = now_epoch`（避免旧备份触发 72h 离线暴掉）；
   - 按 `local_sec = now_epoch + parsed.tz_offset_min * 60` 计算**导入时区下的当前小时** `target_hour`：对于非蛋/非天使阶段，按 `target_hour >= 22 || target_hour < 7` 设定 `pet.sleeping`。
4. **先构造完整 `SaveRecord candidate{}` 并写入 NVS 交替槽**：
   - 直接由 `parsed` + 计算好的候选 `pet` + 最终生效 `species_id` + `setup_done = 1` + `next_seq = save_seq_ + 1`（使用本机序号递增，绝不用备份内旧序号！）构造完整 `candidate` 并计算 CRC32；
   - **不经过依赖旧 `blitter_`/`synth_` 的 `save_now()`**，直接调用 `platform_.storage_write(next_slot, &candidate, sizeof(candidate))`；
   - 若 `storage_write` 失败：**不修改 `save_seq_`、不修改任何运行内存或外设**，立即返回 `StorageError`（HTTP `500`）；（注：`select_latest_save_slot` 同步改为模 2^32 有符号差值 `static_cast<int32_t>(s1.seq - s0.seq) > 0`，`save_now()` 也改为写入成功后再更新 `save_seq_`，消除 `UINT32_MAX` 回绕与失败提前自增问题。）
   - 若 ESP-IDF 底层 `nvs_set_blob` 返回罕见 `ESP_ERR_NVS_REMOVE_FAILED`（或此前未决失败导致存在 `PageState::INVALID` 页），`nvs_save_store.cpp` 在 `nvs_io_mutex()` 保护下按 `nvs.h:305-308` 执行 `nvs_flash_deinit() + nvs_flash_init()` 立即完成尾部去重，再经 `nvs_get_stats() == ESP_OK`（确认无隐藏 `INVALID` 页）+ 逐字节读回一致后才返回成功；任一步失败均 fail-closed 返回 `StorageError`（HTTP `500`）并记录详细错误码（同时 `WifiPortal` 将 `init_cfg.nvs_enable = 0`，避免 `esp_wifi` 持有独立 NVS 句柄）。
5. **NVS 落盘成功后，一次性发布到内存与外设**：
   - 更新 `active_save_slot_ = next_slot`、`save_seq_ = next_seq`、`dirty_save_ = false`；
   - 更新 `pet_`、`lifecycle_mode_`、`setup_done_ = true`、`tz_offset_min_`、`generation_`、`graduated_count_`、`angel_count_`、`brightness_`；
   - 调用 `synth_.set_volume(parsed.volume)`、`pets_.select_by_id(final_species)`、`set_theme(parsed.theme)`；
   - 清理仪式与计时器：`clear_ceremonies()`、`grad_phase_ = 0`、`grad_anim_ms_ = 0`、`grad_noticed_ = pet_.can_graduate()`、`night_sleep_delay_ms_ = 0`、`action_timer_ms_ = 0`；
   - **保持 `scene_` 不变（仍停留在 `Scene::WifiSync`）**；
   - 同步外设：`platform_.set_audio_volume(...)`、`platform_.set_display_brightness(...)`、`platform_.set_tz_offset(tz_offset_min_)`（时区权威来源为 `SaveRecord::tz_offset_min`，冷启动已统一从 `SaveRecord` 读取，不再依赖额外的非原子 `tz_min` 写入；注：`nvs_save_store.cpp` 中的 `nvs_load/save_tz_offset_min` 仅作为无调用方的历史遗留函数保留）。
6. **关于门户自动校时的交互约定**：
   - 导入成功后前端**不刷新整页**（仅局部调用刷新宠物列表/状态显示），因此不会立刻被浏览器自动 `POST /api/time` 覆写刚恢复的时区；
   - 若用户之后主动刷新网页或跨时区重连门户，浏览器自动 `POST /api/time` 按手机当地时区校时属于既有设计，且校时后同时同步更新 `pet_.last_tick_epoch`（防止在无 RTC 兜底时钟设备上出现突跳补算）。

---

## 四、机内 HTTP API 与并发控制（[wifi_portal.cpp](../firmware/components/mochi_esp_common/src/wifi_portal.cpp)）

1. **URI 上限**：`MAX_PORTAL_URI_HANDLERS = 24`（`wifi_portal.hpp`），当前 `routes[]` 实际注册 **23 条**（含本方案的 `GET/POST /api/save` 以及 v1.4 新增的 foods / games 路由），并由 `static_assert(std::size(routes) <= MAX_PORTAL_URI_HANDLERS)` 在编译期兜底。
2. **统一会话鉴权**：`POST /api/auth/unlock` 负责手表 4 位 PIN 恒定时间校验 + 5 次失败会话锁定（`403` / `429`）并签发 `X-Mochi-Token`；后续由 `verify_session_token(self, req)` 统一校验请求头 `X-Mochi-Token`（缺失或失效返回 `401`），供 `POST /api/ota` 与 `GET/POST /api/save` 等受保护路由共享。
3. **严格锁边界与二次资格核验**：
   - **`GET /api/save`**：
     - 锁外先校验 `verify_session_token(self, req)`（失败返回 `401`），再检查 `ota_busy_`（忙返回 `409`）；
     - 在 `app_mutex` 下调用 `app.export_save_msav(buf, sizeof(buf), out_len)`，释放 `app_mutex` 后再发送 HTTP 响应（`200 OK`、`application/octet-stream`、`Content-Disposition: attachment; filename="mochibit_save.msav"`、`Cache-Control: no-store`）。
   - **`POST /api/save`**：
     - 锁外前检：`ota_busy_` 或 `is_ota_pending_verify()` → `409` + `ESP_FAIL`；
     - 锁外鉴权：`verify_session_token(self, req)` 失败 → `401` + `ESP_FAIL`；
     - 锁外读包：`Content-Length` 缺失 → `411` + `ESP_FAIL`；长度不在 `16..4112` → `400` + `ESP_FAIL`；按**剩余截止时间（总上限 3s）**读满全部字节，任何短读/超时均返回 `408` + `ESP_FAIL` 关连接；
     - 锁外预解码：`decode_save_msav(...)` 失败 → `400` JSON；
     - **拿 `app_mutex` 后二次核验**：再次检查 `app.wifi_portal_on()`、`!ota_busy_`、`!is_ota_pending_verify()`（防止上传途中手表端退出 `WifiSync` 与延迟 `httpd_stop()` 竞态！），任一不满足返回 `409`；通过后执行 `app.import_save_backup(parsed)` 并拷贝响应字段；
     - **释放 `app_mutex` 后**再发 HTTP `200` JSON：`{"ok":true,"species":"...","desired_species":"...","fallback_species":false,"generation":1,"stage":3}`（失败则返回 `400` / `500`）。

---

## 五、门户前端 UI 与模拟器互通

1. **门户前端（[wifi_portal.cpp](../firmware/components/mochi_esp_common/src/wifi_portal.cpp)）**：
   - 在 **「系统维护」一级 Tab → 「存档备份 (.msav)」二级胶囊** 内提供「**存档备份与恢复（.msav）**」卡片（复用统一 PIN 解锁后的会话令牌，无需二次输入 PIN）：
     - 「导出存档（.msav）」按钮 → 触发下载 `mochibit_save_YYYYMMDD.msav`；
     - `.msav` 文件选择 + 「恢复存档」按钮（弹出自绘 HTML 二次确认模态框，避免原生 `window.confirm()` 在 Captive Portal WebView 下失效）；恢复成功后**不整页刷新**，仅局部刷新宠物列表与状态提示，若 `fallback_species === true` 明确提示去社区商店重装对应宠物包；
     - 增加单飞锁并在 `otaBusy` 时禁用。
2. **浏览器模拟器互通（[platform/sim_web/index.html](../platform/sim_web/index.html)，已落地）**：
   - 复用同一 `.msav` v1 编解码（`last_tick_epoch` 用 `BigInt` / 双 `u32` 精确读写，与 C++ 共享二进制测试向量）；
   - 模拟器导入真机 `.msav` 时保留模拟器现有 `album` 数据不被清零，支持真机 ↔ 电脑模拟器双向互导。

---

## 六、测试与验收清单

1. **纯编解码单元测试（字节级精确往返）**：
   - 正常编码/解码全字段无损往返（含 `last_tick_epoch` 64 位精度）；
   - 坏魔数、未知 `container_version`、非零 `flags`、长度不匹配、CRC32 篡改、重复 `CORE`、缺失 `CORE`、未知必需分段（`0x8002`）、不支持的 `CORE schema_ver`、全部字段越界值（`hunger=101`/`brightness=0`/`tz=900`/非法 `species_id` 等）全部拒绝；
   - 含未知**可选**扩展分段（`0x0002`）的文件可被 v1 解析器安全跳过并完整还原 `CORE`。
2. **App 级导入/恢复与故障注入单元测试**：
   - 导入同时修改 `theme`、`brightness`、`volume`、`tz`、`mode`、`species`，验证 NVS 落盘后**立即冷重启**全部新设置生效（防旧 `blitter_`/`synth_` 写入）；
   - 故障注入：`storage_write` 返回 `false` 时，验证内存状态（含 `pet_`、`theme`、`volume`、`brightness`、`save_seq_`、`active_save_slot_`）100% 保持原样；
   - `save_seq_` 在 `UINT32_MAX → 0` 回绕时，`select_latest_save_slot` 仍准确选中新槽；
   - 导入 7 天前备份 + 不同时区（如 UTC-5）：验证 `sleeping` 按导入时区精确计算，后续 `tick()` 不触发 72h 离线暴掉；
   - 导入未安装外置物种自动回退 `"mochi"` 且返回 `fallback_species == true`；
   - 模拟上传期间退出 `WifiSync`（`wifi_portal_on() == false`），验证锁内二次核验拦截提交返回 `409`。
3. **双板编译与真机端到端验证**：
   - `waveshare_s3_amoled_216` 与 `esp32s3_st7789_240_3btn` 零警告编通；
   - 真机实测：导出 `.msav` → 修改状态/亮度/音量 → 错 PIN 拦截 `403` → 正确 PIN 恢复 → 断电重启确认新存档生效且 Wi-Fi 凭证不受影响。
