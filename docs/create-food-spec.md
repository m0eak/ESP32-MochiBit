# ESP32-MochiBit `.mfd` 食物插件制作与社区发布规范（玩家 & AI Agent 标准手册）

> **当前交付状态**：
> - ✅ 食物插件管线已实现：Python 打包/验收器 `tools/pack_mfd.py`、C++ `FoodRegistry` 严格解析、Web 模拟器解析及 ESP32 LittleFS `/pets/foods` 热安装均使用 `.mfd` v1；
> - ✅ 固件保留 4 种内置食物，可额外注册最多 32 种外置食物；插件仅向注册表增加食物，不改变内置食物或存档格式；
> - ✅ 社区索引器支持 `mochi-food.json`，公开仓库添加 Topic `esp32-mochibit-food` 后可被自动扫描和校验。

本文面向食物像素美术作者、固件开发者和 AI Agent。依照本文生成的 JSON 与 `.mfd` 可通过项目打包器、本地模拟器和固件解析器的严格校验。

---

## 零、5 分钟做出第一个食物（先跑通，再看规范）

不用先读二进制表。按下面 4 步就能做出并装上第一个食物：

1. **画一张 8×8 ~ 16×16 的小图**（推荐 12×12）。用 ASCII 稿最省事：`.` 是透明，`1`~`9`、`a`~`f` 是调色板色号。
2. **写一份 `<id>.mfd.json`**（可直接复制 `examples/foods/ramen.mfd.json` 再改），最小可运行示例：

```json
{
  "id": "miso",
  "label": "MISO",
  "category": "meal",
  "hunger_gain": 20,
  "happy_gain": 8,
  "energy_gain": 3,
  "width": 8,
  "height": 8,
  "palette": ["#000000", "#30251D", "#E8B95C"],
  "frames": [[
    "........",
    "..1111..",
    ".122221.",
    ".122221.",
    ".122221.",
    "..1111..",
    "...11...",
    "........"
  ]]
}
```

3. **一条命令打包 + 验收**（仅需 Python 标准库）：

```bash
python3 tools/pack_mfd.py pack miso.mfd.json -o miso.mfd
python3 tools/pack_mfd.py validate miso.mfd
```

4. **装进模拟器 / 手表**：拖进 `platform/sim_web/index.html` 预览；真机在门户「本机管理 → 食物」上传，或发布到社区商店后在「社区商店 → 食物」一键安装。

**装完之后在哪里看到？** 主房间点底部「饭团」会打开 **2×2 分页食物菜单**：第 1 页固定 4 种内置食物（左列主食饭团 / 鸡腿，右列甜品饮料 / 蛋糕），你装的外置食物从第 2 页起按 2×2 顺序排布。

> **一句话理解 `.mfd`**：把 `.mfd` 想成一张带说明书的 16×16 贴纸——**调色板**是你那盒蜡笔，**像素**是每个格子里写的蜡笔编号，**CRC32** 是防止文件被改坏的校验码。

ASCII 稿长这样（12×12：`.` 透明，`1` / `2` 是两种颜色）：

```text
............
...111111...
..12222221..
..12222221..
..12222221..
..12222221..
..12222221..
..12222221..
...111111...
....1111....
............
............
```

---

## 一、格式与运行限制

`.mfd`（Mochi Food Data）是 ESP32-MochiBit 食物插件的调色板索引精灵包。包内包括食物属性、显示标签、RGB565 调色板和 1~3 帧像素数据。

| 限制 | 实际值 |
| :--- | :--- |
| 合法包精确最大长度 | **824 字节**（24 字节头 + 16 色调色板 + 3 帧 16×16） |
| 解析器容器硬上限 | 2,048 字节；超过 824 字节仍会因合法字段范围/精确长度被拒绝 |
| 宽、高 | 分别为 8..16 像素，推荐 12×12 |
| 帧数 | 1..3 |
| 调色板槽 | 2..16，索引 0 为透明 |
| ID | `[a-z0-9_-]{1,15}`；禁止内置 ID `rice`、`drink`、`meat`、`cake` |
| 注册容量 | 4 种 ROM 内置 + 最多 32 种外置食物 |

外置食物像素包按需加载。每个外置条目在 RAM 中保存少量元数据，选中食物时再读取并校验 `.mfd` 像素数据。添加或删除食物不改变 `.msav`/NVS 存档布局。

### 食用动画帧映射与拒吃规则

引擎执行三口进食（`portions_left: 3 → 2 → 1`），并按帧数裁剪或切帧：

| `frame_count` | 第 1 口（剩 3 份） | 第 2 口（剩 2 份） | 第 3 口（剩 1 份） |
| :---: | :---: | :---: | :---: |
| 1 | 帧 0（全宽 `w`） | 帧 0（保留左侧约 2/3 宽） | 帧 0（保留左侧约 1/3 宽） |
| 2 | 帧 0（全宽 `w`） | 帧 1（全宽 `w`） | 帧 1（保留左半宽） |
| 3 | 帧 0（全宽 `w`） | 帧 1（全宽 `w`） | 帧 2（全宽 `w`） |

1/2 帧包会配合引擎从右向左逐步啃食裁切；3 帧包逐口完整绘制三种状态，建议依次表现「完整 → 咬掉一口 → 仅剩碗底/残块」（参见 `examples/foods/ramen.mfd.json`）。帧尺寸和调色板在同一包内固定。

**吃饱拒吃与状态门槛**（`PetState::feed_item`）：
- 蛋（`Egg`）、天使（`Angel`）或睡眠（`sleeping`）状态下拒绝一切投喂；
- **主食（`category = 0 / "meal"`）**：当 `hunger >= 100` 时摇头拒吃（显示 `FULL!`）；
- **甜品（`category = 1 / "snack"`）**：当 `hunger >= 100 && happiness >= 100` 时才拒吃（即吃饱但心情未满时仍可投喂甜品哄开心）。

---

## 二、`.mfd` v1 二进制精确格式

所有多字节数值均为 Little-Endian（小端）。像素按帧顺序、每帧行优先存储；像素值是调色板索引，不是 RGB 数值。

```text
Offset  Size       Type       Field             约束
------  ---------  ---------  ----------------  -------------------------------------------
0       4          char[4]    magic             ASCII "MFD1"
4       1          uint8      version           固定 1
5       1          uint8      category          0 = Meal，1 = Snack
6       1          uint8      hunger_gain       0..40
7       1          uint8      happy_gain        0..25
8       1          uint8      energy_gain       0..15；三项增益之和必须 > 0
9       1          uint8      width             8..16
10      1          uint8      height            8..16
11      1          uint8      frame_count       1..3
12      1          uint8      palette_size      2..16，含透明槽
13      1          uint8      flags             固定 0
14      6          char[6]    label             1..5 个 ASCII `[A-Z0-9 /-]` 字符，NUL 补齐
20      4          uint32     crc32             IEEE CRC32，小端
24      2*P        uint16[]   palette_rgb565    P 项 RGB565 小端调色板；像素索引 0 透明
24+2*P  F*W*H      uint8[]    frames            像素索引；每像素 < P，每帧至少一个非零像素
```

其中 `P = palette_size`、`F = frame_count`、`W = width`、`H = height`。文件长度必须严格等于：

```text
24 + 2*P + F*W*H
```

CRC 为标准 IEEE 802.3 CRC32（zlib `crc32`）：计算 `header[0..19] || bytes[24..EOF]`，即**跳过 CRC 字段本身**，对头部前 20 字节、调色板和帧像素连续计算。CRC 字段自身以 uint32 小端写入。尾随字节、短包、坏 CRC、空白帧和越界调色板索引均会被拒绝。

RGB888 转 RGB565：

```python
rgb565 = ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)
```

---

## 三、用 ASCII 像素稿制作食物

建议从 `examples/foods/ramen.mfd.json` 复制结构开始。JSON 根对象字段如下：

| 字段 | 必需 | 规则 |
| :--- | :---: | :--- |
| `id` | 是 | 小写严格 slug；不能是 `rice`、`drink`、`meat`、`cake` |
| `label` | 是 | 1..5 个大写 ASCII 字符，仅 `[A-Z0-9 /-]`；会显示在小屏 HUD |
| `category` | 否 | `"meal"`（默认）或 `"snack"`；也接受数值 0/1 |
| `hunger_gain` | 否 | 默认 0，上限 40 |
| `happy_gain` | 否 | 默认 0，上限 25 |
| `energy_gain` | 否 | 默认 0，上限 15；三项不能全为 0 |
| `width`, `height` | 是 | 各 8..16 |
| `palette` | 是 | 2..16 个 `#RRGGBB` 字符串；槽 0 建议 `#000000` 且索引 0 永远透明 |
| `frames` | 是 | 1..3 帧，每帧为等宽 ASCII 行数组或整数索引数组 |

ASCII 帧使用十六进制字符作像素索引：`.` 或空格为 0；`1`..`9`、`a`..`f`/`A`..`F` 表示索引 1..15。每行字符数必须等于 `width`，行数必须等于 `height`。字符索引必须小于 palette 长度，且每帧至少有一个非零像素。也可用每帧 `width*height` 个整数表示像素。

最小可运行示例见上方 **§零、5 分钟做出第一个食物** 中的 `miso.mfd.json`（完整 3 帧拉面参考见 `examples/foods/ramen.mfd.json`）。

首个调色板槽保留给透明像素。运行时由**像素索引 0** 表示透明；当前 C++/Python 校验器不强制 palette[0] 的 RGB565 数值为 0，因此将它写成 `#000000` 是规范建议而非拒收条件。不要依赖其 RGB565 颜色绘制可见像素。ASCII 网格使用十六进制字符，因此 10..15 分别用 A..F 表示。

---

## 四、打包、验收与本地试用

打包器仅使用 Python 标准库，无需 Pillow 或其他依赖。

```bash
python3 tools/pack_mfd.py pack examples/foods/ramen.mfd.json -o /tmp/ramen.mfd
python3 tools/pack_mfd.py validate /tmp/ramen.mfd
```

`pack` 会校验字段并输出 `[PASS] packed ...`；`validate` 输出 JSON 元数据。校验已有包时 ID 取文件名 stem 并转小写，因此文件应按合法 ID 命名，例如 `miso.mfd`。如需手工调用 API：`tools/pack_mfd.py` 中的 `pack_mfd(...)` 和 `validate_mfd(...)` 与固件解析约束一致。

Web 模拟器可在 `platform/sim_web/index.html` 的食物插件入口加载 `.mfd`；真机可在管理门户「本机管理 → 食物」上传，或通过「社区商店 → 食物」一键安装。设备端存储路径为 LittleFS `/pets/foods/<id>.mfd`，HTTP API 为 `PUT /api/foods/<id>[?overwrite=1]`（重名未确认时返回 `409 {"ok":false,"exists":true,"id":"...","error":"..."}`，门户弹出确认框后再带 `?overwrite=1` 覆盖）与 `DELETE /api/foods/<id>`，均需携带管理门户 `X-Mochi-Token`。不能覆盖或删除内置食物；容量满（32 个外置）时新 ID 注册失败，替换已有外置 ID 不额外占槽。

应用喂食时先加载并校验插件精灵快照，成功后才修改宠物属性；文件丢失或损坏不会先行应用增益。

安装写盘前还会做**块对齐 + 32 KiB 余量**的空间检查（`needed = round_up_4k(包长) + 32 KiB`，替换同名文件时因 `.tmp` 与旧文件短暂共存也仍需完整预留）：分区剩余不足时直接返回 **`507 Insufficient Storage`**，且不破坏已有文件。

---

## 五、发布到社区食物商店

社区扫描器使用 GitHub Topic **`esp32-mochibit-food`**、清单名 **`mochi-food.json`**、二进制扩展名 `.mfd`。仓库应为公开、非 Fork、未归档仓库。

### 单食物仓库结构

```text
ESP32-MochiBit-Food-Miso/
├── mochi-food.json
├── miso.mfd
├── miso.mfd.json       # 可选：可编辑的源像素稿
├── preview.png         # 推荐，<= 512 KiB
└── README.md           # 可选
```

清单示例：

```json
{
  "schema_version": 1,
  "id": "miso",
  "name": "MISO",
  "author": "your-github-handle",
  "version": "1.0.0",
  "description": "暖心味噌汤像素食物",
  "mfd": "miso.mfd",
  "preview": "preview.png",
  "tags": ["soup", "meal"],
  "license": "MIT"
}
```

`schema_version` 必须是整数 1。`id` 必须匹配 `[a-z0-9_-]{1,15}` 且不能使用四个内置 ID；`name` 为 1..15 个可打印 ASCII 字符；`mfd` 是仓库内相对路径，后缀 `.mfd`，内容须通过完整 v1 校验。可选 `preview` 路径必须在仓库内，扩展名为 `.png`、`.jpg`、`.jpeg` 或 `.webp`，文件不超过 512 KiB。远端 `mochi-food.json` 单文件上限 **`65,536 B`（64 KiB）**；索引器截断上限为 `author <= 32`、`version <= 24`、`description <= 140`、`license <= 32`、`tags` 最多 `8` 项（每项 `<= 24` 字符）。

合集使用根对象 `foods` 数组，单仓最多 16 项；根级 `author`、`license`、`version` 会继承到未单独设置这些字段的食物对象。每个数组项仍需自己的 `id`、`mfd` 和可选元数据。

### 本地清单和二进制验收

```bash
python3 tools/pack_mfd.py validate miso.mfd
python3 tools/pet_registry_indexer.py --kind food --validate-local .
```

第二条命令应返回 `[PASS]`。完成后将仓库设为公开并添加 `esp32-mochibit-food` Topic，即可进入定时社区扫描。手表「社区商店 → 食物」同时支持 **GitHub Topic**、**自建 Forgejo / Gitea**（需开启 `[cors]`）和**自定义统一 `registry.json`**（上限 `1 MiB`）三种数据源，也支持粘贴完整 GitHub / Forgejo 仓库地址直装，并通过设备 `GET /api/foods` 返回的整包 IEEE `crc32` 自动检测已装食物是否有新版本可升级（`version` 仅用于展示）。

---

## 六、交给 AI Agent 的制作任务模板

```text
请阅读 docs/create-food-spec.md，并为 ESP32-MochiBit 制作一个食物插件。
食物设定：[填写主题]；ID：[1..15 位小写字母/数字/_/-，不可为 rice/drink/meat/cake]。
产出 <id>.mfd.json 和 <id>.mfd。尺寸使用 8..16 像素，帧数 1..3，palette 为 2..16 项且索引 0 透明；label 使用 1..5 位大写 ASCII。属性增益不得超过 hunger 40、happy 25、energy 15，且至少一项大于 0。
用 python3 tools/pack_mfd.py pack <id>.mfd.json -o <id>.mfd 打包，再用 validate 验收。需要发布时创建 mochi-food.json，并运行 python3 tools/pet_registry_indexer.py --kind food --validate-local .。
```

---

## 七、常见拒收原因与排错清单

| 现象 / 报错 | 原因与修复方式 |
| :--- | :--- |
| `reserved built-in food id` | 使用了 `rice` / `drink` / `meat` / `cake`，请更换其他小写 slug |
| `invalid label` / `label tail not zero-padded` | `label` 含小写字母、中文或超过 5 字符；须为 1..5 位大写 ASCII `[A-Z0-9 /-]` |
| `invalid nutrition gains` | 超过单项上限（`hunger<=40`、`happy<=25`、`energy<=15`）或三项全为 0 |
| `frame X is blank` / `pixel >= palette_size` | 某帧全透明（全 0），或 ASCII 字符对应的十六进制色号 `>= len(palette)` |
| `CRC32 mismatch` / `length mismatch` | 手工改了二进制字节未重算 CRC，或混入尾随字节；请用 `tools/pack_mfd.py pack` 重新生成 |
| `HTTP 409 {"exists":true}` | 手表 LittleFS 已存在同 ID 食物（含孤儿文件），在门户确认覆盖（`?overwrite=1`）即可 |
| `food catalog full` | 外置食物已达 32 个上限，请先删除不需要的外置食物 |
