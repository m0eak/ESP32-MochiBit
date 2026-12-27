# ESP32-MochiBit 玩家使用手册（v1.4.5）

> 本手册与 **[在线交互版说明书](https://m0eak.github.io/ESP32-MochiBit/manual/)**（仓内原件 [`docs/manual/index.html`](manual/index.html)）共用同一份数据源 [`docs/manual/manual-data.js`](manual/manual-data.js)。  
> 官网版支持**点击顶部三键或屏幕图标直接跳转并自动画线演示**，以下为适合 GitHub / 离线阅读的 8 页完整静态图解。

---

## 一、主房间与顶部三颗物理按键

![主房间与顶部三颗物理按键图解](manual/rendered/main_room_guide.png)

## 二、养成状态页（FOOD / MOOD / 换宠 / SET>）

![养成状态页图解](manual/rendered/stats_guide.png)

## 三、2×2 分页食物菜单

![2×2 分页食物菜单图解](manual/rendered/food_menu_guide.png)

## 四、2×2 小游戏菜单与 MochiVM 沙箱

![2×2 小游戏菜单图解](manual/rendered/game_menu_guide.png)

## 五、系统设置 1/3（SYS：亮度 / 音量 / Wi-Fi 入口）

![系统设置 1/3 图解](manual/rendered/settings_sys_guide.png)

## 六、时间与时区设置 2/3（TIME：±1 分钟精调 / UTC 时区）

![时间与时区设置 2/3 图解](manual/rendered/settings_time_guide.png)

## 七、玩法与难度设置 3/3（GAME：COZY 温馨 / HARD 硬核）

![玩法与难度设置 3/3 图解](manual/rendered/settings_game_guide.png)

## 八、Wi-Fi 门户同步屏（WPA2 热点 + 一次性 4 位 PIN）

![Wi-Fi 门户同步屏图解](manual/rendered/wifi_sync_guide.png)

---

## 九、更多操作与生命周期说明

### 1. 首次开机引导屏（`SETUP 1/1`）
首次全新刷机启动后，手表会先进入时间与时区引导屏：点 `< / >` 依次调好小时（`HR`）、分钟（`MN`）和时区（`TZ`，北京时间 `+08`），点底部的 **`START!`** 即可正式领养第一颗宠物蛋（连过一次手机 Wi-Fi 门户后也会自动精准校时）。

### 2. 顶部三键（Waveshare 2.16"）与无触控三键板（ST7789 240×240）
- **Waveshare 2.16" 白色方盒（面向屏幕）**：**左键（`GPIO0 / BOOT`）** 开关状态页/返回（断电按住插 USB 进下载模式救砖），**中键（`PWR`）** 锁屏/唤醒，**右键（`GPIO18 / USER`）** 切换三套主题。
- **4 MiB 无触控 ST7789 三键样板**：**左键（`GPIO4`）** 与 **右键（`GPIO6`）** 在功能槽/菜单格/选项间移动，**中键（`GPIO5`）** 短按确认、**长按 ≥ 700 ms** 返回上一级或打开状态页。

### 3. 成年毕业（`TRIP!`）与硬核天使复活（`BYE! TAP EGG`）
- **满 120 小时毕业送别**：宠物成年且陪伴满 120 小时后，主房间顶栏下方会出现闪烁的 **`TRIP!`** 横幅；点击横幅进入告别画面，看到 **`BYE BYE! TAP SEND`** 后轻点屏幕目送它挥手远行，房间会留下新一颗 **下一代宠物蛋（`G2 / G3...`）**，摇晃手表 5 次即可加速孵化。
- **硬核模式（`HARD`）**：若长期不投喂、不清理导致生病恶化，宠物会化作天使并提示 **`BYE! TAP EGG`**；点击屏幕即可领养下一代新蛋（`COZY` 温馨模式下永不饿死）。

### 4. 手机管理门户要点（v1.4.5）
- **4 位 PIN 安全解锁**：每次进入手表 Wi-Fi 门户都会生成新的 4 位 PIN（连错 5 次将锁定本次会话，在手表上点 `EXIT AP` 重进即可刷新）。
- **缺失宠物一键找回**：若导入旧存档或清空外置分区导致原宠物包缺失，手表暂以内置 `MOCHI` 替身渲染并完整保留原物种意图；门户顶部黄色横幅提供「**去商店找原宠物安装 →**」（自动置顶并标 `原存档匹配`）与「**永久切回 MOCHI**」两个直达按钮。
- **社区商店升级与覆盖保护**：商店通过整包 CRC32 自动标记已装插件为「有新版本」或「已是最新」；上传或安装同名插件时会弹出自定义确认框防误覆盖。
- **接果子示范小游戏（`CATCH`）**：点击屏幕左半边向左移一格、右半边向右移一格，支持 **5 车道吃豆人式边界循环穿越**（最左再左跳最右，反之亦然），过半程自动提速；所有小游戏统一得分 `≥ 60%` 触发 `WIN!` 庆祝，结算动画期间自动屏蔽误触。

### 5. 浏览器 1:1 模拟器快捷键
打开 [`platform/sim_web/index.html`](../platform/sim_web/index.html) 试玩时可用键盘操作：`Space` 摇晃 · `T` 切换主题 · `S` 状态页 · `P` 锁屏 · `W` 计步 · `=` 快进 1 小时 · `← / → / Enter / Esc` 控制小游戏与菜单。

---

### 后续改固件功能后，如何更新本手册？

无需手动截屏、也不用 PS/Figma 重画引线，只需 2 步：
1. 在 [`docs/manual/manual-data.js`](manual/manual-data.js) 修改对应页面的文字或坐标；
2. 运行一键刷新脚本自动抓取模拟器新界面、重新导出全部 8 张高清 PNG 并做交互校验：
   ```bash
   python3 tools/update_manual_assets.py
   ```
   *(如果只改了文案或标注位置、界面本身没变，加 `--export-only` 5 秒就能重导全部 PNG。)*
