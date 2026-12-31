# 更新日志（Changelog）

> 每次发版前在顶部添加对应 `## vX.Y.Z` 章节，`release-ota.yml` 会自动将本章节同步到 **GitHub Release 正文** 与手表 OTA 清单 `latest.json`（若未填写对应版本章节，则自动提取上一版本以来的 Git 提交记录作为兜底）。

## v1.4.9
- 新增：发版流水线自动读取 `CHANGELOG.md` 对应章节作为 GitHub Release 与手表 OTA 更新说明（未填写时自动提取上一版本至今的 Git 提交记录兜底）。
- 优化：手表门户 OTA 升级卡片支持多行展示「新增 / 修复 / 优化」更新日志。

## v1.4.8
- 新增：宠物生病时，主界面底部第 2 格按钮图标由红色水滴切换为 8×7 像素红色针筒（固件与 1:1 浏览器模拟器同步）。

## v1.4.7
- 修复：线上 GitHub Pages OTA 下载受 CDN `gzip` 压缩导致 `Content-Length` 与解压后体积不符而报错的问题；现改由流式解压累加体积与设备端硬件 SHA-256 严格校验。
- 提示：从 `v1.4.6` 及更早版本升级到 `v1.4.7+` 时，因旧固件内置门户含旧校验，请先从 GitHub Release 下载 `waveshare_s3_amoled_216_v1.4.7_app.bin` 走门户「方式 2：本地离线升级」过渡一次，之后即可全程一键线上 OTA。

## v1.4.6
- 调整：发版与 OTA 流水线暂注释未实测的 `esp32s3_st7789_240_3btn` 预编译产物（源码完整保留，待真机实测后恢复），线上 Release 与 OTA 仅发布已全链路真机实测的 Waveshare 2.16" AMOLED 固件。
- 文档：更新 README 实机测试范围说明与固件版本徽章。

## v1.4.5
- 新增：门户「系统维护 → 固件升级」内置官方 GitHub Pages OTA 默认源（`https://m0eak.github.io/ESP32-MochiBit/ota/latest.json`）与「恢复默认源」按钮。
- 完善：完成公开仓库脱敏、GPLv3 开源协议、8 页交互与静态图文说明书、创作者 Skill 及社区商店三类示范插件（宠物 / 食物 / 小游戏）上线准备。
