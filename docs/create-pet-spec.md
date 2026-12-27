# ESP32-MochiBit `.tspr` 宠物包制作与社区发布规范（玩家 & AI Agent 标准手册）

> **当前交付状态**：
> - ✅ **全链路已可用**：Python 制作/清洗导出管线（`tools/asset_pipeline.py`）、C++17 内核热加载与严格校验、本地 Web 模拟器（`platform/sim_web/index.html`）、ESP32-S3 真机 LittleFS `/pets` 持久化存储、STA/AP 双模手机管理门户与社区商店一键安装均已上线；
> - ✅ **社区自动收录**：按本文第六章建公开 GitHub 仓库并打上 Topic `esp32-mochibit-pet`，即可被自动校验收录至社区宠物商店。

本文档可直接交给 **社区玩家** 或 **任意 AI Agent**，按本规范产出的 `.tspr` 文件与社区仓库可在 Web 模拟器与真机固件中零修改热导入。

---

## 一、`.tspr` 格式与容量限制

`.tspr`（**T**iny **SPR**ite）是我们为 **ESP32-MochiBit（80×80 点阵电子宠物内核）** 定制的极简私有二进制精灵格式：
- **零解码开销**：直接读入内存按调色板索引查表刷屏，无需 PNG 解码库；
- **体积超小**：轻量 4 帧版约 **4 KB**，完整三阶 12 帧版约 **12 KB**；
- **容量与加载上限**：`pets` LittleFS 分区在 **16 MiB 板型（`waveshare_s3_amoled_216`）为 9.875 MiB**，在 **4 MiB 无 PSRAM 板型（`esp32s3_st7789_240_3btn`）为 896 KiB**（8 MiB 模板为 3.875 MiB）。运行时最多同时加载 **32 只外置宠物 + 1 只内置保底 `MOCHI`（共 33 只）**，解析器容器硬上限 **36,940 字节**（4/12 帧规格下最大合法包体积为 **27,724 字节**）。

---

## 二、两档标准规格（仅接受 4 帧或 12 帧）

解析器严格要求 `frame_count` 为 **`4`** 或 **`12`**（其他帧数如 1/2/5/13 帧一律拒绝导入，防止缺动作或静默丢帧）：

### 档位 A：轻量版（`frame_count = 4`，约 4 KB）
包含 1 组 4 态动画，不同成长阶段由引擎自动演绎（`BABY` 自动生成同配色 14×12 小团子 → `CHILD` 72% 缩放 + 小蝴蝶结 → `ADULT` 100% 全尺寸 + 分支皇冠羽翼）：

| 帧序号 | 动作名 | 必须画出的表情与姿势规范 |
| :---: | :--- | :--- |
| `0` | `IDLE`（待机） | 正面/微侧可爱立绘，睁眼，脚底贴近画布底部 |
| `1` | `HAPPY`（开心） | 弯弯笑眼（`^ ^`）、张嘴微笑或举手跳跃感 |
| `2` | `EAT`（张大嘴吃） | **必须明显大张嘴（啊呜/粉舌头）**，**严禁把食物画死在脸上**（饭团由引擎统一掉落并 3 口吃光） |
| `3` | `SLEEP`（睡觉） | 趴下/蜷缩闭眼，**不要把 `Z` 字母画进精灵图**（睡觉 `Z` 由引擎统一上飘渲染） |

### 档位 B：完整三阶版（`frame_count = 12`，约 12 KB，推荐！）
包含 3 个成长阶段各自的 4 态动画，引擎按阶段原生 1:1 播放，不再使用自动幼团或 72% 缩放：

| 帧序号 | 进化阶段 | 4 帧顺序（每行 4 格） | 建议视觉体型（32×32 内，脚底对齐底边） |
| :---: | :--- | :--- | :--- |
| `0, 1, 2, 3` | **`1·BABY`（幼年期）** | `BABY_IDLE`, `BABY_HAPPY`, `BABY_EAT`, `BABY_SLEEP` | 娇小圆润（约 `14×14 ~ 18×18` 居中靠下） |
| `4, 5, 6, 7` | **`2·CHILD`（成长期）** | `CHILD_IDLE`, `CHILD_HAPPY`, `CHILD_EAT`, `CHILD_SLEEP` | 中等活泼（约 `20×20 ~ 24×24` 居中靠下） |
| `8, 9, 10, 11` | **`3·ADULT`（完全体）** | `ADULT_IDLE`, `ADULT_HAPPY`, `ADULT_EAT`, `ADULT_SLEEP` | 完整大气（约 `26×26 ~ 30×30` 居中靠下） |

> **对齐铁律**：所有帧角色**脚底尽量贴近 32×32 下边缘（`y = 29..31`）**，防止站立浮空；头顶留 `3~6 px` 以便贴合皇冠/蝴蝶结。

---

## 三、`.tspr` 二进制精确规范 & 强校验清单

所有多字节整型均为 **Little-Endian（小端序）**：

```text
Offset  Size        Type      Field         Constraints (C++ 与 Web 强制校验)
------  ----------  --------  ------------  ----------------------------------------------------
0       4 bytes     char[4]   magic         固定 ASCII "TSPR" (0x54 0x53 0x50 0x52)
4       2 bytes     uint16    width         精灵宽度：1..48（推荐 32）
6       2 bytes     uint16    height        精灵高度：1..48（推荐 32）
8       1 byte      uint8     frame_count   严格为 4 或 12
9       1 byte      uint8     fps           保留元数据，导出固定填 4（当前动作节奏由引擎统一驱动）
10      1 byte      uint8     palette_size  总色槽数 P：2..32（含索引 0 透明槽；即 1..31 个可见色）
11      1 byte      uint8     reserved      写 0（读取端忽略）
12      2*P bytes   uint16[]  palette       RGB565 小端数组；palette[0] 恒为透明槽（写 0x0000）
12+2*P  F*W*H bytes uint8[]   frames        行优先像素索引：0 = 透明，1..P-1 = 可见颜色
```

### 上传强校验规则（任一不满足立即拒收）
1. **文件精确长度**：必须**严格等于** `12 + 2*P + F*W*H`（多一个尾部垃圾字节或少一个字节都会拒收，且总大小 `<= 36,940` 字节）；
2. **非空白帧校验**：**每一帧必须至少包含 1 个非零可见像素**（防止某帧全透明导致吃饭/睡觉时宠物消失）；
3. **像素索引边界**：所有像素值必须 `< palette_size`；
4. **文件命名与 ID 规范**：
   - 文件名主体（不含 `.tspr` 后缀，自动转小写）必须严格匹配 **`^[a-z0-9_-]{1,15}$`**（例如 `kitsune.tspr`、`cat_01.tspr`）；
   - **禁止中文、空格、特殊符号或超过 15 个字符**，防止静默撞名或截断；
   - **`mochi` 为固件内置保底保留名**：若通过门户直传 `PUT /api/pets/mochi`，系统会自动映射为外置 `mochi_ext`（显示名 `MOCHI2`），不会覆盖内置保底槽，且随时可删除（社区清单 `mochi-pet.json` 中禁止使用 `mochi`）；
   - 上传与已有外置宠物同名的 ID 时，`PUT /api/pets/<id>` 未带 `?overwrite=1` 会返回 `409 Conflict`（JSON 含 `{"ok":false,"exists":true,"id":"...","error":"..."}`），门户弹出自定义确认框后再带 `?overwrite=1` 原子热替换；写盘前还会校验块对齐空间预算（`round_up_4k(len) + 32 KiB`），剩余空间不足返回 `507 Insufficient Storage`。

### RGB888 → RGB565 转换公式
```python
rgb565 = ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)
```

### 调色板建议（兼顾 AMOLED 纯黑发光 & 复古绿底 LCD）
1. 索引 `0` 恒为透明背景；
2. 索引 `1` 建议放最深轮廓/眼睛色（如 `#1F1D2F`），复古 LCD 主题会自动映射为深墨色；
3. 总可见色建议 **6 ~ 10 色**（命令行 `--colors` 指定的是**可见色上限 `1..31`**，导出时会自动加上 `0` 号透明槽，例如 `--colors 8` 最多得到 `9` 个色槽）。

---

## 四、使用 `tools/asset_pipeline.py` 一键打包与验收

### 环境依赖
需要 Python 3 + `Pillow` + `numpy`：
```bash
pip install pillow numpy
```

### 原图准备注意事项（避免切格吃边或估网格失真）
- **等大分格、无分割线**：2×2 或 4×3 图的所有格子尺寸必须严格等大，纯色平底（如 `#00FF00`），无边框线和文字；
- **每格四周留白**：脚本切格时会自动向内裁掉每格四边至少 `2px`（防止格子边缘黑线混入），所以角色不要紧贴格子最外缘；
- **已知整数倍放大或原生 1× 像素图务必传 `--pitch`**：
  - 例如你手绘了一张原生 1× 像素的 4×3 精灵图（整图 `128×96`，每格就是原生 `32×32`），请显式加 **`--pitch 1`**（否则自动网格估算会误判步长导致缩丢细节）；
  - 若是整数 4× 放大图（每格 `128×128` 对应 `32×32`），加 **`--pitch 4`** 最精准；
  - 若是 AI（如 Nano Banana）生成的大图且像素步长未知，省略 `--pitch` 让脚本自动估网格即可。

### 1. 轻量 4 帧（2×2 精灵图 → 4KB `.tspr`）
```bash
python3 tools/asset_pipeline.py \
  --input assets/raw/my_pet_2x2.png \
  --mode sheet2x2 --size 32 --colors 8 \
  --out-dir assets/processed \
  --prefix mypet
```

### 2. 完整三阶 12 帧（4 列 × 3 行精灵图 → 12KB `.tspr`）
```bash
python3 tools/asset_pipeline.py \
  --input assets/raw/my_pet_4x3.png \
  --mode sheet4x3 --size 32 --colors 10 \
  --out-dir assets/processed \
  --prefix mypet
```
*(若原图是原生 1× `128×96` 像素表，在命令里补上 `--pitch 1`。)*

### 3. 验收与导入
1. 打开示例输出路径 `assets/processed/mypet_sheet_clean_x8.png` 肉眼确认：无 mixels、无背景残留、无空白帧、第 3 列 `EAT` 嘴巴张大清晰；
2. 把示例输出路径 `assets/processed/mypet.tspr` 拖入本地 Web 模拟器（`platform/sim_web/index.html`）右上角传宠区，立刻免重启试玩三阶段进化、喂饭、睡觉和毕业动画！
   - ⚠️ **注意区分 Web 模拟器的图片入口**：直接拖普通 PNG/JPG 到 Web 模拟器只会把**整张图当作单图**自动派生 4 帧（仅适合单角色快速尝鲜）；**2×2 或 4×3 精灵表请务必先走上面 Python 脚本生成 `.tspr` 再拖入！**

---

## 五、直接复制给 AI Agent / Nano Banana 的制宠提示词模板

### 1. 给图像模型（Nano Banana）的 4×3 完整三阶原图提示词
```text
Create a crisp 4-column by 3-row retro pixel art sprite sheet of an original cute virtual pet [宠物设定，如：小水獭/小柴犬/小狐狸] on a solid flat pure #00FF00 chroma-key green background, with NO grid lines, NO borders, NO text, and NO shadows on the background.

Layout (strictly 4 columns x 3 rows, equal cell sizes, keep safe green margin around every cell edge, character feet aligned near the bottom of each cell):
- Row 1 (BABY stage, tiny round cute baby silhouette ~50% height):
  Col 1: Idle standing | Col 2: Happy smiling (^ ^) | Col 3: Wide-open mouth biting ("ahhh", NO food drawn!) | Col 4: Curled up sleeping with closed eyes (NO "Z" text)
- Row 2 (CHILD stage, medium playful junior silhouette ~72% height):
  Col 1: Idle standing | Col 2: Happy smiling (^ ^) | Col 3: Wide-open mouth biting (NO food drawn!) | Col 4: Sleeping with closed eyes (NO "Z" text)
- Row 3 (ADULT stage, full heroic adult silhouette ~90% height):
  Col 1: Idle standing | Col 2: Happy smiling (^ ^) | Col 3: Wide-open mouth biting (NO food drawn!) | Col 4: Sleeping with closed eyes (NO "Z" text)

Pixel art style rules:
- Authentic 32x32 low-res pixel art aesthetic, strict uniform pixel grid, NO mixels, NO anti-aliasing, NO gradients.
- Limited 7-color palette shared across all 12 sprites, dark crisp 1px outer outline, bright readable silhouette that pops on a pure black AMOLED screen.
```

### 2. 给任意编程/多模态 AI Agent 的一键任务指令（复制即用）
> 你正在为 **ESP32-MochiBit** 点阵电子宠物制作一只新的自定义宠物 `.tspr` 文件与社区仓库。请严格阅读并遵循 `docs/create-pet-spec.md`：
> 1. 宠物主题：`[填写你想要的宠物，如：像素小狐狸]`，宠物 ID：`[严格 1~15 位小写英文/数字/_/-，如：kitsune，不可用 mochi]`；
> 2. 生成 **12 帧完整三阶（`BABY / CHILD / ADULT` 各 4 态：`IDLE / HAPPY / EAT大张嘴不带食物 / SLEEP闭眼不带Z`）** 的 `32×32` 像素精灵（可见色 `6~10` 色，另加索引 0 透明槽，索引 1 为深色轮廓，脚底对齐底边）；
> 3. 如果使用图像模型生成 4×3 原图，运行 `python3 tools/asset_pipeline.py --input <raw_4x3.png> --mode sheet4x3 --size 32 --colors 10 --out-dir . --prefix kitsune`（原生 1× `128×96` 像素图加 `--pitch 1`）；如果是脚本直绘，直接按文档第三节写出精确长度为 `12 + 2*P + 12*32*32` 的 `kitsune.tspr`；
> 4. 按文档第六章在仓库根目录生成 `mochi-pet.json`、`kitsune.tspr` 与 `preview.png`，运行 `python3 tools/pet_registry_indexer.py --validate-local .` 确保返回 `[PASS]`。

---

## 六、发布到社区宠物商店（GitHub Topic 自动发现规范）

ESP32-MochiBit 支持类似插件市场的**零后端社区宠物商店**：任何开发者只需把自己的宠物包推到公开 GitHub 仓库并打上统一 Topic，即可被自动校验并收录进商店列表，玩家在手表连上家里 Wi-Fi 后用手机浏览器即可**一键浏览与安装**。

### 1. 仓库命名与 Topic 约定

| 项目 | 规范 | 说明 |
| :--- | :--- | :--- |
| **GitHub Topic（必填）** | **`esp32-mochibit-pet`** | 社区自动发现的唯一机器标签（GitHub Topic 强制小写，请勿改动拼写） |
| **仓库命名（推荐）** | **`ESP32-MochiBit-Pet-<名称>`** | 例如 `ESP32-MochiBit-Pet-Corgi`、`ESP32-MochiBit-Pet-Kitsune` |
| **仓库可见性** | `Public`（非 Fork、非 Archived） | 索引器自动跳过 Fork 与归档仓库 |

### 2. 仓库根目录标准结构

```text
ESP32-MochiBit-Pet-Corgi/
├── mochi-pet.json      # 必填：宠物元数据清单（schema_version = 1）
├── corgi.tspr          # 必填：严格符合第三章规范的 4 帧或 12 帧精灵包
├── preview.png         # 推荐：商店卡片展示图（PNG/JPG/WebP，<= 512 KB）
└── README.md           # 可选：宠物设定与致谢说明
```

### 3. `mochi-pet.json` 清单格式（v1）

**单宠物仓库（推荐）：**

```json
{
  "schema_version": 1,
  "id": "corgi",
  "name": "CORGI",
  "author": "your-github-handle",
  "version": "1.0.0",
  "description": "短腿柯基三阶点阵宠物包（12帧完整成长动画）",
  "tspr": "corgi.tspr",
  "preview": "preview.png",
  "tags": ["dog", "cute", "12-frames"],
  "license": "MIT"
}
```

**多宠物合集仓库（可选，单仓最多 8 只）：**

```json
{
  "schema_version": 1,
  "author": "your-github-handle",
  "license": "MIT",
  "pets": [
    {
      "id": "poyo",
      "name": "POYO",
      "description": "薄荷史莱姆",
      "tspr": "packs/poyo.tspr",
      "preview": "packs/poyo.png",
      "tags": ["slime"]
    },
    {
      "id": "rex",
      "name": "REX",
      "description": "像素小恐龙",
      "tspr": "packs/rex.tspr",
      "preview": "packs/rex.png",
      "tags": ["dino"]
    }
  ]
}
```

#### 清单字段强校验约束（任一不满足会被索引器自动拦截）
1. `schema_version`：固定为整数 `1`；
2. `id`：严格匹配 **`^[a-z0-9_-]{1,15}$`**，且**禁止使用固件内置保留名 `mochi`**；
3. `name`：1~15 位可打印 ASCII 字符（设备端 `sanitize_pet_name` 会过滤为 `[A-Z0-9 -]` 并截断至 **8** 字符，状态页 HUD 按 **6** 字符 `%.6s` 显示，冷重启后默认按 `id` 大写显示；中文简介请写在 `description`）；
4. `tspr`：仓库内相对路径，必须以 `.tspr` 结尾（禁止 `..` 或绝对路径），文件内容必须通过第三章全部二进制校验（含 4/12 帧、精确字节长度 `<= 36,940`、无空白帧）；
5. `preview`（可选）：仓库内相对路径，后缀限 `.png / .jpg / .jpeg / .webp`，单文件 `<= 512 KB`；
6. **远端清单与元数据限制**：`mochi-pet.json` 单文件上限 **`65,536 B`（64 KiB）**；多宠物合集 `pets` 数组条目若省略 `author` / `license` / `version`，会自动继承根对象对应字段；索引器截断上限为 `author <= 32`、`version <= 24`、`description <= 140`、`license <= 32`、`tags` 最多 `8` 项（每项 `<= 24` 字符）。

### 4. 发布前本地一键自检

在把仓库推送到 GitHub 之前，直接用主仓库自带的零依赖校验脚本自检（无需安装任何第三方 Python 包）：

```bash
python3 tools/pet_registry_indexer.py --validate-local /path/to/ESP32-MochiBit-Pet-Corgi
```

看到 `[PASS] 1 valid plugin(s) in ...` 即代表格式 100% 合规。

### 5. 收录、多数据源与更新检测

1. **三种商店数据源**：手表「社区商店」统一支持 **GitHub Topic（`esp32-mochibit-pet`）**、**自建 Forgejo / Gitea 站点**（需开启 `[cors] ENABLED = true` 与 `ALLOW_DOMAIN = *`）以及**自定义统一 `registry.json`**（单文件上限 `1 MiB`）。主仓库定时任务（`.github/workflows/update-pet-registry.yml`）每 6 小时自动扫描前 100 个公开仓库并锁定 Commit SHA 生成统一索引（手表实时直扫取前 30 个、Web 模拟器取前 20 个）；
2. **立即尝鲜与升级检测**：玩家可在门户「社区商店」直接输入 `owner/repo` 或完整 GitHub / Forgejo 仓库 URL 直装；门户会比对设备 `GET /api/pets` 返回的整包 IEEE `crc32` 与商店远端文件指纹（必要时最多探测 8 个已装插件），自动显示「有新版本 / 升级插件 ↑」或「已是最新 ✓」（`version` 字段仅用于展示）；
3. **关于网络连接**：纯离线热点 `MOCHI-AP`（`192.168.4.1`）下手机无外网访问能力；请先在管理页「Wi-Fi」一级 Tab 保存一次家里 2.4GHz Wi-Fi，之后手表进入 `AP>` 会自动接入局域网并显示局域网 IP，手机连同一 Wi-Fi 打开该 IP、输入手表屏幕上的 4 位 PIN 解锁，即可在「社区商店」按「宠物 / 食物 / 小游戏」三类浏览并一键安装到手表（户外无家 Wi-Fi 时自动回退为 `MOCHI-AP` 本地上传，热点密码为屏幕显示的 `MOCHI<PIN>`）。
