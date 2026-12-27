# ESP32-MochiBit 管理门户 UI 视觉升级说明（v1.4.4+）

> **实现源码**：[wifi_portal.cpp](../firmware/components/mochi_esp_common/src/wifi_portal.cpp)（静态样式与骨架位于 `L44–L318`，完整 `<style>` 位于 `L47–L109`）。本文档记录设计系统、Design Tokens、Flash 体积预算与 390px 移动端验收基线。

---

## 1. 视觉定调与核心改进

将原有通用 GitHub Dark 开发者后台风格统一升级为呼应真机 AMOLED 点阵的 **「掌上像素硬件伴侣（Retro-Modern Pocket Hardware Companion）」**：

- **材质与层次**：纯黑底 `#07090c` 叠加轻量 CSS 像素点阵暗纹（`radial-gradient(#52e8f210 1px,#0000 1.5px) 0 0/6px 6px`），顶栏采用呼吸绿灯状态点 + 终端感 `#msg` 状态栏。
- **导航权重分离**：一级 4 Tab 改为顶部吸顶的实心发光青色胶囊（`.tab.on`）；二级筛选（宠物/食物/小游戏、OTA/存档）改为下划线指示 + 等宽字体计数徽章（`.segb.on::after`）。
- **安全解锁屏（`#auth-lock`）**：加入 149 字节内联像素 Mochi SVG（青身粉腮，带阶梯式轻微跳动动画）与 4 格独立等宽 PIN 输入槽。
- **卡片与控件升级**：
  - `.thumb` 升级为 `52×52` 暗箱像素展示台（`image-rendering: pixelated`）；
  - 文件上传框通过纯 CSS `::file-selector-button` + 虚线点阵槽美化（零 JS 改动、Captive Portal WebView 兼容）；
  - OTA 进度条（`#ota-bar` / `#ota-mbar`）升级为分段发光 LED 样式（与原有 `setOtaProgress()` 仅更新 `width` 的逻辑 100% 兼容）；
  - 高危确认弹窗（`#cfm-modal`）增加琥珀金顶边与 `!` 警示角标。

---

## 2. Design Tokens

| Token | 色值 / 定义 | 用途 |
|---|---|---|
| `--bg` / `--wl` | `#07090c` / `#05070a` | 页面底色 / 暗箱槽与输入井 |
| `--l1` / `--l2` / `--l3` | `#0e1217` / `#131920` / `#1a222b` | 卡片 / 列表行 / 次级按钮底色 |
| `--ln` / `--ln2` | `#222b35` / `#2f3a47` | 普通边框 / 强调边框 |
| `--tx` / `--t2` / `--t3` | `#e8f0f3` / `#98a5b0` / `#6b7884` | 主文字 / 次级文字 / 占位提示 |
| `--cy` / `--mi` / `--au` / `--pk` / `--rd` | `#52e8f2` / `#6cebb2` / `#ffd65c` / `#ff6b9d` / `#ff6b7a` | 主操作青 / 成功薄荷绿 / 升级与警告金 / 腮红粉 / 删除红 |
| `--hi` / `--r2` / `--r3` | `#ffffff0d` / `10px` / `14px` | 卡片内高光 / 常规圆角 / 面板圆角 |
| `--mono` / `--dot` | `ui-monospace,Menlo,Consolas,monospace` / `radial-gradient(...)` | 等宽状态与 PIN 字体 / AMOLED 点阵微底纹 |

---

## 3. 工程体积与约束核对

- **DOM 契约**：`92` 个既有 `id` 与 `data-t/data-g/data-s` 100% 保留，`<script>` 业务逻辑与 `apiFetch` / `storeFetch` 令牌隔离零改动。
- **净增字节**：`wifi_portal.cpp`（及 `kPortalHtml`）实测净增 **`+3,856 B`**（`205,937 → 209,793 B`，低于 `≤ 4,096 B` Flash 预算），零外部字体、零 CDN、零 Base64 大图，纯热点 `192.168.4.1` 完全离线可用。
- **真实浏览器 E2E 复核修正**：在 Chromium 390×844 下真实聚焦输入 4 位 PIN（`4827`）时发现末尾 `letter-spacing` 曾导致 `input.pin-input` 横向滚动 `6px`，已将输入框内宽放宽至 `252px`（4 格背景精准锁在 `212px` 并居中 `calc(50% - 106px)`），复测 `scrollLeft == 0` 且所有页面横向溢出 `0px`、零控制台报错。
