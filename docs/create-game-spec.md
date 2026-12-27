# ESP32-MochiBit `.mgm` 小游戏制作与社区发布规范（玩家 & AI Agent 标准手册）

> **当前交付状态**：
> - ✅ MochiVM v1 `.mgm` 沙盒已实现：Python 汇编/打包/静态验收器 `tools/mgm_compiler.py`、C++ 固件解析和 VM、Web 模拟器实现均采用同一格式与指令 ABI；
> - ✅ 小游戏可使用三键 `left/right/ok` 与可选触摸输入，宿主管理 HUD、退出、运行预算和统一结算；
> - ✅ 社区索引器支持 `mochi-game.json`，公开仓库添加 Topic `esp32-mochibit-game` 后可被自动扫描和校验。

本文是给游戏作者、固件开发者和 AI Agent 的完整制作指南。游戏包是**受限字节码**，不是原生二进制或任意脚本；VM 只开放本文列出的运算、内存、绘图、声音和结算调用。

---

## 零、先看懂一个游戏（5 分钟上手）

先别读二进制表和 opcode 表。一个 `.mgm` 游戏本质上只有两段代码：**`init`**（进场跑一次）和 **`tick`**（每帧跑一次，宿主约每 50 ms 调一次）。`tick` 里做三件事：读输入 → 画一帧 → 判断是否结束。

下面的 **HELLO** 是最小可玩样例（已用 `tools/mgm_compiler.py` 实测编译通过，142 字节）：一个方块每帧右移 2 格并循环回到左侧，按下 `ok` 即结束并结算满分。

```json
{
  "id": "hello",
  "label": "HELLO",
  "palette": ["#000000", "#F2CC60"],
  "char_map": {".": 0, "#": 1},
  "icon": [
    "..####..",
    ".#....#.",
    ".#.##.#.",
    ".#....#.",
    "..####..",
    "........",
    "..####..",
    "........"
  ],
  "vars": {"x": 0},
  "code": [
    "init:",
    "  PUSH 0",
    "  STORE_I @x",
    "  HALT",
    "tick:",
    "  LOAD_I @x",
    "  PUSH 30",
    "  PUSH 8",
    "  PUSH 8",
    "  PUSH 17",
    "  SYS RECT",
    "  LOAD_I @x",
    "  PUSH 2",
    "  ADD",
    "  PUSH 64",
    "  MOD",
    "  STORE_I @x",
    "  SYS INPUT",
    "  PUSH 4",
    "  AND",
    "  JZ done",
    "  PUSH 1",
    "  PUSH 1",
    "  SYS FINISH",
    "done:",
    "  HALT"
  ]
}
```

编译并验收：

```bash
python3 tools/mgm_compiler.py compile hello.mgm.json -o hello.mgm
python3 tools/mgm_compiler.py validate hello.mgm --id hello
```

**三步改造法**：改 `icon` 的 ASCII 图案做菜单图标 → 改 `palette` 换配色 → 改 `tick` 里的一个数值（如 `PUSH 2` 移动速度、`PUSH 8` 方块大小）看画面变化。

**四个术语的白话版**：

- **字节码 / opcode**：编译器把汇编翻译成的“小指令表”，每条指令以 1 个字节开头（所以叫 opcode），后面跟立即数；
- **操作数栈**：一块 64 格的“盘子摞”，`PUSH` 放盘子、`ADD` 拿走两个放回一个结果；
- **预算**：每帧最多 32 笔绘图、累计 4,096 像素、最多 2 个音效，`tick` 最多 2,000 条指令 / 15 ms，超了判违规；
- **trap（熔断）**：游戏违规（死循环、除零、越界等）时宿主立刻把你踢回主房间，宠物数值不变，本次运行期该游戏显示 `ERR` 且不再启动。

---

## 一、制作流程与硬限制

建议从 `examples/games/catch.mgm.json` 复制结构，修改菜单图标、调色板、精灵和代码，再由编译器输出 `.mgm`。

| 项目 | 限制 |
| :--- | :--- |
| 包格式/版本 | `MGM1`，容器版本 1，VM API 版本 1 |
| 包大小 | 32..8,192 字节，且必须与头部声明的各段长度精确相等 |
| ID | `[a-z0-9_-]{1,15}`；保留 ID `guess_lr` |
| 标签 | 1..5 个大写 ASCII `[A-Z0-9 /-]` 字符 |
| 调色板 | 2..32 个 RGB565 槽，索引 0 透明 |
| 菜单图标 | 宽、高各 8..16；像素索引 `< min(palette_size,16)`，至少一个非零像素 |
| 精灵 | 最多 8 个；单个宽、高各 1..24；总像素数据最多 3,584 字节 |
| 常量池 | 最多 512 字节；用于 ASCII 文本和只读查表 |
| 字节码 | 1..3,072 字节 |
| 每次 VM 回调 | init 4,000 条、tick 2,000 条指令；15 ms 墙钟预算 |
| 每次回调宿主预算（`init` 与 `tick` 独立重置计数） | 最多 32 次绘图调用、累计最多 4,096 像素写入；最多 2 次 SFX |
| 单局时限 | 120 秒 |
| 设备端外置上限 | 最多 **16** 个外置游戏（`MAX_EXTERNAL_GAMES`）；加上内置 `guess_lr`，游戏菜单按 2×2 分页陈列 |

VM 数据值为 32 位有符号整数。社区游戏不直接访问宠物状态、NVS、文件系统或网络。游戏通过一次 `SYS FINISH(score,max_score)` 请求结算；宿主最多接受一次，插件不能自行保存或增发奖励。

---

## 二、`.mgm` v1 二进制容器

多字节字段和像素精灵表 offset 均为小端。头部固定 32 字节：

```text
Offset  Size  Field             约束
------  ----  ----------------  -----------------------------------------------------
0       4     magic             ASCII "MGM1"
4       1     version           1
5       1     vm_api_version    1
6       1     flags             bit 0 = uses_pet_sprite；bit 1..7 必须 0
7       1     sprite_count      0..8
8       1     palette_size      2..32
9       1     icon_w            8..16
10      1     icon_h            8..16
11      1     reserved          0
12      2     entry_init        bytecode 中合法指令起始地址
14      2     entry_tick        bytecode 中合法指令起始地址
16      2     code_size         1..3072
18      2     const_size        0..512
20      6     label             1..5 个大写 ASCII 字符，尾部 NUL 填充
26      2     sprite_data_size  0..3584
28      4     crc32             IEEE CRC32，小端
```

头部后 payload 顺序固定：

```text
palette:       palette_size * uint16 RGB565 LE（索引 0 透明）
icon_pixels:   icon_w * icon_h 个 uint8 索引；每项 < min(palette_size,16)
sprite_table:  sprite_count 个 { uint8 w, uint8 h, uint16 offset }，共 4 字节/项
sprite_pixels: sprite_data_size 个 uint8 索引；每项 < palette_size
const_pool:    const_size 字节
bytecode:      code_size 字节
```

每个精灵的宽高为 1..24，范围 `[offset, offset + w*h)` 必须在 sprite pixel 数据内，所有精灵范围不得重叠。图标不得全透明。精确文件长度：

```text
32 + 2*P + icon_w*icon_h + 4*S + sprite_data_size + const_size + code_size
```

其中 `P=palette_size`、`S=sprite_count`。CRC 使用 IEEE CRC32：`header[0..27] || payload`，跳过 header 的 CRC 字段 `[28..31]`。解析器还会完整扫描字节码，拒绝未知操作码/syscall、截断指令、非指令边界入口和非法跳转/调用目标。静态校验不会执行游戏代码。

---

## 三、MochiVM v1 指令集

指令以一个 opcode 字节开始；立即数按表中的小端编码。汇编器支持 `PUSH <int>` 伪指令，按值选择 `PUSH_I8`、`PUSH_I16` 或 `PUSH_I32`。标签用于分支目标。行内 `;` 后为注释。

| Opcode | 十六进制 | 编码/栈行为 | 说明 |
| :--- | :---: | :--- | :--- |
| `HALT` | `0x00` | 无操作数 | 结束当前 init/tick 回调 |
| `PUSH_I8` / `I16` / `I32` | `0x01`/`0x02`/`0x03` | 有符号 1/2/4 字节；push | 压入立即数（汇编支持 `PUSH <int>` 自动选最短编码） |
| `POP` / `DUP` / `SWAP` / `OVER` | `0x04`..`0x07` | 操作数栈 | 丢弃顶项、复制顶项、交换顶两项、复制次顶项到顶端 |
| `ADD`/`SUB`/`MUL`/`DIV`/`MOD` | `0x10`..`0x14` | `a b` → `a op b` | 32 位补码整数算术；除数 0 或 `INT32_MIN / -1` trap |
| `NEG` / `ABS` | `0x15` / `0x16` | `a` → 结果 | 取负、绝对值（32 位补码回绕） |
| `AND` / `OR` / `XOR` | `0x18`..`0x1A` | `a b` → 结果 | 按位与/或/异或 |
| `SHL` / `SHR` | `0x1B` / `0x1C` | `a shift` → 结果 | 移位量按 `& 31` 截断（`SHR` 为算术右移） |
| `EQ`/`NEQ`/`LT`/`LE`/`GT`/`GE` | `0x20`..`0x25` | `a b` → `0`/`1` | 有符号比较 |
| `LOAD` | `0x30` | `index` → `memory[index]` | 动态读 256 个 32 位内存槽之一 |
| `STORE` | `0x31` | `index value` → 空 | 动态写内存（先压 `index`、再压 `value`）；`index` 必须 `0..255` |
| `LOAD_I u8` | `0x32` | → `memory[index]` | 立即地址读取（汇编支持 `@var`） |
| `STORE_I u8` | `0x33` | `value` → 空 | 立即地址写入（汇编支持 `@var`） |
| `JMP u16` | `0x40` | 无 | 无条件跳转到字节码偏移（标签） |
| `JZ` / `JNZ u16` | `0x41` / `0x42` | pop 条件 | 条件为 0 / 非 0 时跳转 |
| `CALL u16` | `0x43` | 无 | 调用子程序；调用深度最多 16 |
| `RET` | `0x44` | 无 | 返回；空调用栈时等价于 `HALT` |
| `SYS u8` | `0x50` | 依 syscall | 调用下表宿主服务 |

操作数栈容量为 64；下溢、溢出、内存地址越界、调用栈溢出、PC 越界或预算耗尽都会 trap 并安全结束游戏。VM 用确定性的 32 位补码运算；不要依赖溢出以外的主机语言行为。

---

## 四、Syscall ABI（参数按压栈顺序）

绘图调用按列出的顺序依次压入参数，再执行 `SYS <name>`。这些 syscall 消耗参数；查询类 syscall 将返回值 push 到栈上。

| Syscall | ID | 栈参数/返回 | 语义 |
| :--- | :---: | :--- | :--- |
| `INPUT` | `0x01` | `()` → bitmask | bit0 left，bit1 right，bit2 ok，bit3 touch_down；宿主在每次 `tick` 前拷贝待处理输入并清零锁存，同一回调内多次 `SYS INPUT` 返回同一掩码（`init` 阶段恒为 `0`） |
| `TOUCH_X` | `0x02` | `()` → x | `0..79`（仅当 `INPUT & 8` 置位有效；无触控或 `init` 阶段返回 `0`） |
| `TOUCH_Y` | `0x03` | `()` → y | `12..79`（仅当 `INPUT & 8` 置位有效，宿主不把 HUD 顶栏触摸传入游戏；无触控或 `init` 阶段返回 `0`） |
| `ELAPSED_MS` | `0x04` | `()` → ms | 当前局已运行时间（`init` 阶段返回 `0`） |
| `RAND` | `0x05` | `(max)` → int | `0..max-1`；`max<=0` 返回 `0` |
| `PIXEL` | `0x11` | `(x,y,color)` | 绘制一个点（计 1 绘图调用，屏内计 1 px） |
| `RECT` | `0x12` | `(x,y,w,h,color)` | 绘制矩形（裁剪至安全区后计 `cw*ch` px） |
| `TEXT` | `0x13` | `(x,y,const_off,len,color)` | 从常量池绘制定长文本（内置 `glyph_5x7` 仅支持 `0-9`、`A-Z`（小写折大写）、空格及 `:%/-+!?<>.`）；`0<=len<=16` 且范围须在常量池内，按 `len*35` px 计预算 |
| `DRAW_SPRITE` | `0x14` | `(sprite_idx,x,y,flip_x)` | 绘制包内精灵（`0 <= sprite_idx < sprite_count`） |
| `DRAW_PET` | `0x15` | `(frame_idx,x,y,size,flip_x)` | 绘制当前宠物精灵（`size` 夹紧到 `12..32`）；须在头部声明 `uses_pet_sprite: true` |
| `SFX` | `0x20` | `(sfx_id)` | `0` Beep、`1` Happy、`2` Feed、`3` Alert、`4` EvolveFanfare；每次回调最多 2 次，非法 ID 立即 trap |
| `FINISH` | `0x30` | `(score,max_score)` | 请求结束并结算；仅第一次有效，`score` 夹到 `0..65535`，`max_score` 夹到 `1..65535` |

坐标绘制区为 80×80 屏幕的 `x=0..79, y=12..79`，顶栏 `y=0..11` 属于宿主 HUD。宿主会裁剪绘制操作到游戏区域，并对每次回调（`init` 与 `tick` 各自独立重置）限制最多 32 次绘图调用及 4,096 个写像素；超过预算将触发保护。作者仍应主动裁剪坐标和矩形尺寸，避免画面异常或过早耗尽预算。

以 `PUSH` 表达参数时，栈顺序例如 `RECT`（参数按左至右压栈，syscall 从栈顶开始弹出）：

```text
PUSH 10   ; x
PUSH 20   ; y
PUSH 12   ; w
PUSH 4    ; h
PUSH 3    ; color index
SYS RECT
```

普通颜色参数 `0..9` 映射到固件 UI 调色板；要引用 `.mgm` 自带调色板，传 `16 + palette_index`（索引 `0..31`）。其中 `palette[0]` 会被编译器与固件/渲染器强制清零：包内精灵像素索引 `0` 表示透明，在 `PIXEL`/`RECT`/`TEXT` 颜色参数中传 `16`（`16+0`）固定绘制 RGB565 纯黑 `0x0000`，自定义可见色请从 `17`（`16+1`）开始引用（JSON `palette[0]` 建议写 `"#000000"`）；传入越界颜色值（如 `10..15`、`<0` 或 `>= 16 + palette_size`）会安全回退为当前主题 `UI_FG`。`DRAW_SPRITE` 自动使用游戏调色板，`DRAW_PET` 使用当前宠物调色板。

`TEXT` 常量按 `consts` 对象的插入顺序连续编码为 ASCII；汇编器的 `$off:name`、`$len:name` 分别替换为该字符串在常量池中的偏移和长度。

---

## 五、游戏 JSON 源文件与编译

根字段及约束：

| 字段 | 作用 |
| :--- | :--- |
| `id` | 可选但建议填写；严格 slug，不能为 `guess_lr` |
| `label` | 必需，1..5 个大写 ASCII 字符 |
| `uses_pet_sprite` | 可选布尔值；使用 `DRAW_PET` 时设 `true` |
| `palette` | 必需 RGB888 `#RRGGBB` 列表，2..32 项；编译器将槽 0 强制设为透明 0 |
| `char_map` | 必需；ASCII 字符到调色板索引的映射，`.` 通常映射 0 |
| `icon` | 必需；8..16 宽高的等宽字符串行，使用 `char_map` 字符 |
| `sprites` | 可选；每个精灵为等宽字符串行数组，宽高各 1..24，最多 8 个 |
| `consts` | 可选；名称到 ASCII 字符串的对象，编码总长度 <=512 字节 |
| `vars` | 可选；变量名到 0..255 内存槽的映射 |
| `entry_init`, `entry_tick` | 可选，默认 `init` 和 `tick`；名称必须对应 `code` 标签 |
| `code` | 必需；MochiVM 汇编行数组，字节码 1..3072 字节 |

`icon` 和精灵网格的所有行必须等宽，字符必须在 `char_map` 中，像素值合法且图标至少有一个非透明像素。菜单图标索引额外限制为 `< min(palette_size,16)`，运行精灵可使用完整调色板。

打包并校验：

```bash
python3 tools/mgm_compiler.py compile examples/games/catch.mgm.json -o /tmp/catch.mgm
python3 tools/mgm_compiler.py validate /tmp/catch.mgm --id catch
```

编译成功打印 `[PASS] compiled ...`；`validate` 输出 JSON 元数据。编译器和校验器仅使用 Python 标准库。编译器会静态验证指令结构、分支目标和 syscall 编号，但不能证明游戏逻辑正确，也不能保证运行时不超预算。

### 编写 tick 时的约定

- `init` 通常初始化内存并以 `HALT` 返回；`tick` 每个宿主帧执行一次并以 `HALT` 返回。
- 使用 256 个内存槽保存状态；`vars` 只是将名称映射到槽位，不是具备自动初始化或类型的语言变量。显式初始化每个要读取的槽。
- 使用 `INPUT` 读取按键边沿位：左 1、右 2、确认 4、触摸 8。必须保证三键设备可玩；触摸应是增强输入。
- 通过 `ELAPSED_MS` 或自己的内存计数器安排时间；宿主每帧通常按约 50 ms tick，但以输入的 elapsed 值更适合真实时间计时。
- 结束时调用一次 `FINISH` 并随后 `HALT`。游戏也可一直运行，由 120 秒宿主时限结束。
- 退出由宿主仲裁，插件不能拦截顶栏退出或 `NavBack` 长按。不得把顶栏作为游戏绘图区。

---

## 六、运行安全、熔断兜底与统一 60% 结算

进入小游戏需通过固件的宠物状态门槛（非蛋/非天使/未入睡且精力 `>= 10`）；每局最长 120 秒。宿主拥有宠物状态、存档、顶栏 HUD 和退出流程。

### 开机零执行与异常熔断（Boot-Safe & Circuit-Breaker）
- **开机零字节码执行**：冷启动扫描 LittleFS `/pets/games/*.mgm` 会执行**完整静态校验**（固定头、CRC32、图标/精灵区与全部指令边界/跳转目标），但**零字节码执行**，坏游戏不会导致手表无法开机。
- **运行期熔断**：任一游戏触发 VM trap（如死循环超指令预算、超时、除零、越界）时，宿主立即安全退回主房间且**零属性变动**，同时将该游戏在本次运行期标为 `faulted`（菜单卡片显示 `ERR` 拒绝再启动，门户 `GET /api/games` 展示具体 `fault_reason` 供一键删除；重启或覆盖安装修复包后清除标记）。

### 统一 60% 过关判定与结算防误触
社区与内置小游戏共享同一套百分比结算体验（`tama::games::is_game_win`）：

- **属性结算（`PetState::apply_game_reward`）**：
  - `score == 0`：不增加心情，仅扣 4 点体力；
  - `score > 0`：按 `clamp(score/max_score, 0..1)` 线性折算心情 `+4..+20`，并扣 8 点体力、4 点饱食；
  - VM 会将 `max_score` 夹到 `1..65,535` 再交给宿主，请务必传入与玩法匹配的合理满分（如 `examples/games/catch.mgm.json` 采用 **5 车道吃豆人式边界循环穿越 + 左右半屏触控 + 过半加速**、`max_score = 15`，拿 9 分即 60% 过关）。
- **动画与防误触护栏（`v1.4.1+`）**：
  - **达标过关（`score * 100 >= max_score * 60`，即 ≥ 60%）**：返回主房间播放 **2.0 秒** `Happy` 开心连跳 + `WIN!` + 开心音效；
  - **未达 60%**：播放 **1.4 秒** 轻轻左右摇头鼓励动画 + `TRY!` + 提示音效；
  - **防误触保护**：在上述 2.0 秒 / 1.4 秒结算动画期间，主房间会屏蔽全部触控与导航/功能键（仅电源键可用），防止激烈操作结束瞬间误点底部「睡眠 / 喂食 / 清理」。
- 主动中止（点顶栏 / `NavBack`）或 VM trap：安全回到主房间，不更改属性；重复 `FINISH` 调用被忽略。

运行时还实施每次回调 4,000 / 2,000 条指令和 15 ms 墙钟预算；绘图与声音受每帧 32 次调用 / 4,096 像素 / 2 次 SFX 硬限制。设备端存储路径为 LittleFS `/pets/games/<id>.mgm`，HTTP API 为 `PUT /api/games/<id>[?overwrite=1]`（重名未确认返 `409 {"ok":false,"exists":true,"id":"...","error":"..."}`；写盘前做块对齐 `round_up_4k(len) + 32 KiB` 空间预检，不足返 `507 Insufficient Storage`）与 `DELETE /api/games/<id>`（不可删内置 `guess_lr`），均需 `X-Mochi-Token`。建议让正常游戏留有明显预算余量。

---

## 七、发布到社区小游戏商店

索引器识别 Topic **`esp32-mochibit-game`**、清单 **`mochi-game.json`** 和 `.mgm` 文件。仓库应公开、非 Fork、未归档。

```text
ESP32-MochiBit-Game-Catch/
├── mochi-game.json
├── catch.mgm
├── catch.mgm.json       # 推荐：可编辑源文件
├── preview.png          # 推荐，<= 512 KiB
└── README.md
```

单游戏清单：

```json
{
  "schema_version": 1,
  "id": "catch",
  "name": "CATCH",
  "author": "your-github-handle",
  "version": "1.0.0",
  "description": "用三键接住落下的点心",
  "mgm": "catch.mgm",
  "preview": "preview.png",
  "tags": ["arcade", "catch"],
  "license": "MIT"
}
```

`schema_version` 固定为整数 1；ID 必须满足 `[a-z0-9_-]{1,15}` 且不能为 `guess_lr`；`name` 为 1..15 个可打印 ASCII 字符；`mgm` 为仓库内相对路径且 `.mgm` 内容通过完整静态校验。可选 preview 仅允许 PNG/JPG/JPEG/WebP，最大 512 KiB。远端 `mochi-game.json` 单文件上限 **`65,536 B`（64 KiB）**；索引器截断上限为 `author <= 32`、`version <= 24`、`description <= 140`、`license <= 32`、`tags` 最多 `8` 项（每项 `<= 24` 字符）。合集可用 `games` 数组，每个仓库最多 8 个游戏；根级 `author`、`license`、`version` 可被数组条目继承。

发布前运行：

```bash
python3 tools/mgm_compiler.py validate catch.mgm --id catch
python3 tools/pet_registry_indexer.py --kind game --validate-local .
```

校验通过后将仓库设为公开并添加 Topic `esp32-mochibit-game`。手表「社区商店 → 小游戏」同时支持 **GitHub Topic**、**自建 Forgejo / Gitea**（需开启 `[cors]`）和**自定义统一 `registry.json`**（上限 `1 MiB`）三种数据源，也支持粘贴完整 GitHub / Forgejo 仓库地址直装，并通过设备 `GET /api/games` 返回的整包 IEEE `crc32` 自动检测已装小游戏是否有新版本可升级（`version` 仅用于展示）。

---

## 八、给 AI Agent 的完整开发任务模板

```text
请阅读 docs/create-game-spec.md，并为 ESP32-MochiBit 实现一个 MochiVM v1 小游戏。
游戏主题：[填写]；ID：[1..15 位小写字母/数字/_/-，不可用 guess_lr]；胜利目标：[填写]。
从 examples/games/catch.mgm.json 复制源结构。菜单图标必须为 8..16 像素网格；调色板 2..32 项；精灵最多 8 个且每个不大于 24x24；consts <=512 字节；字节码 <=3072 字节。
只使用本文定义的指令和 syscall。init/tick 结束时 HALT；三键 left/right/ok 必须能完成核心玩法；触摸只作可选增强。游戏绘图限制在 y=12..79，控制每帧绘图调用/像素并避免超过 15ms 和 VM 指令预算。正常结束时只调用一次 SYS FINISH，传入有意义的 score/max_score。
用 python3 tools/mgm_compiler.py compile <id>.mgm.json -o <id>.mgm，再运行 python3 tools/mgm_compiler.py validate <id>.mgm --id <id>；发布前生成 mochi-game.json 并运行 python3 tools/pet_registry_indexer.py --kind game --validate-local .。
```

---

## 九、常见校验失败与运行期 Trap 排错表

| 报错 / `fault_reason` | 原因与修复方式 |
| :--- | :--- |
| `Invalid branch/call target` | `JMP`/`JZ`/`JNZ`/`CALL` 指向非指令边界或越出 `code_size`，请使用汇编标签而非手算偏移 |
| `Icon pixel index exceeds min(palette_size, 16)` | 菜单图标仅能使用调色板前 16 色槽（`0..15`），超出请调整 `char_map` 或重排调色板 |
| `Overlapping sprite pixel ranges` | 精灵表区间重叠（使用 `tools/mgm_compiler.py compile` 自动打包可避免） |
| `pet_sprite_not_declared` | 代码调用了 `SYS DRAW_PET` 但 JSON 未设 `"uses_pet_sprite": true` |
| `text_oob` / `sprite_idx_oob` | `SYS TEXT` 长度 `> 16` 或越出 `const_pool`，或 `DRAW_SPRITE` 索引越出 `sprites` 数量 |
| `insn_budget_exceeded` / `wall_clock_timeout` | 死循环或单帧逻辑过重（超 `init 4000 / tick 2000` 指令或超 `15 ms`），请精简循环 |
| `draw_call_budget_exceeded` / `pixel_budget_exceeded` | 单帧绘图超过 `32` 次或累计写入超过 `4,096` px（注意 `TEXT` 按 `len*35` px 计费，且不要用全屏 `80×68` `RECT` 清屏） |
| `sfx_budget_exceeded` / `invalid_sfx_id` | 单帧 `SYS SFX` 超过 `2` 次，或传入了 `0..4` 之外的音效编号 |
| `div_by_zero` / `int32_div_overflow` / `mem_oob_load` / `mem_oob_store` / `stack_underflow` / `stack_overflow` | 除数为 0（`div_by_zero`）或 `DIV`/`MOD` 遇到 `INT32_MIN / -1`（`int32_div_overflow`）、内存下标超出 `0..255`（注意 `STORE` 先压 `index` 再压 `value`）、或操作数栈未配平（深度上限 64） |
