/**
 * ESP32-MochiBit Interactive & Static Manual — Single Source of Truth
 *
 * Reused across:
 *   1. Official website interactive manual (animated SVG leader lines, click-to-jump navigation & auto-demo)
 *   2. Static PNG export for GitHub docs/user-manual.md (?mode=static&scene=<id>)
 *   3. Multi-language editions (swap strings only; keep all screen coordinates)
 *
 * Refresh all screenshots & exported PNGs in one command:
 *   python3 tools/update_manual_assets.py
 *
 * Hardware layout matches Waveshare ESP32-S3-Touch-AMOLED-2.16 (white matte cube,
 * 480x480 AMOLED, 3 physical buttons in a row along the top edge: Left / Center PWR / Right).
 */
window.MOCHI_MANUAL = {
  product: "ESP32-MochiBit",
  version: "v1.4.5",
  chassis: {
    model: "Waveshare ESP32-S3-Touch-AMOLED-2.16（白色方盒 · 顶部三键）",
    photo: null,
    screenRect: { x: 8.5, y: 8.5, w: 83, h: 83, radius: 11 },
    hardwareAnchors: {
      btn_left:  { x: 27, y: -1.5, edge: "top", rise: 14, label: "左键 · GPIO0/BOOT" },
      btn_pwr:   { x: 50, y: -1.5, edge: "top", rise: 28, label: "中键 · PWR 锁屏" },
      btn_right: { x: 73, y: -1.5, edge: "top", rise: 14, label: "右键 · GPIO18/USER" }
    }
  },
  scenes: [
    {
      id: "main_room",
      tab: "主房间",
      title: "日常主界面与顶部三颗物理按键",
      summary: "点击顶部左键、状态栏、饭团或手柄，可直接跳入对应页面自动演示。",
      screen: "./screens/main_room.png",
      callouts: [
        {
          id: "hw_left",
          side: "left",
          hardware: "btn_left",
          goto: "stats",
          gotoLabel: "点击进入状态页",
          label: "顶部左键 · 状态页",
          gesture: "左键 GPIO0/BOOT",
          detail: "一键打开 / 退出状态页，在菜单/设置/游戏/Wi-Fi 门户中也可直接返回主房间（断电按住插 USB 进救砖下载模式）。"
        },
        {
          id: "topbar",
          side: "left",
          anchor: [24, 7.5],
          box: [2, 1.5, 96, 12],
          goto: "stats",
          gotoLabel: "点击进入状态页",
          label: "顶部状态栏",
          gesture: "点击进状态页",
          detail: "显示本地时间、真实电池电量与 4 颗心情爱心；点击直接跳入状态页演示（菜单页内点顶栏可快速返回主房间）。"
        },
        {
          id: "food_btn",
          side: "left",
          anchor: [10, 87],
          box: [2, 84, 16, 14],
          goto: "food_menu",
          gotoLabel: "点击进入食物菜单",
          label: "投喂菜单",
          gesture: "点击进食物页",
          detail: "打开 2×2 分页食物菜单（内置主食/甜品 + 最多 32 种社区 .mfd 食物）；吃饱时摇头显示 FULL! 拒吃。"
        },
        {
          id: "clean_btn",
          side: "left",
          anchor: [30, 94],
          box: [22, 84, 16, 14],
          label: "清洁与打针",
          gesture: "底部第 2 格",
          detail: "生病时打针治疗；有便便且清醒时冲水波浪清屏并开心三连跳（也可直接点房间右侧便便清理）。"
        },
        {
          id: "hw_pwr",
          side: "right",
          hardware: "btn_pwr",
          label: "顶部中键 · 锁屏息屏",
          gesture: "顶部中键",
          detail: "短按一键锁屏息屏或唤醒 AMOLED 屏幕省电；Wi-Fi 门户同步与毕业走秀期间自动防误触锁屏。"
        },
        {
          id: "hw_right",
          side: "right",
          hardware: "btn_right",
          label: "顶部右键 · 切换主题",
          gesture: "右键 GPIO18/USER",
          detail: "一键循环切换 AMOLED 发光 / 复古绿底 LCD / 现代全彩三套点阵主题（与底部第 5 格调色盘同步）。"
        },
        {
          id: "pet_poop",
          side: "right",
          anchor: [87, 63],
          box: [28, 36, 70, 38],
          label: "宠物互动与便便告警",
          gesture: "轻点 / 摇一摇",
          detail: "点宠物或摇晃手表可互动（蛋阶段摇 5 次加速孵化）；右侧冒红色感叹号与便便时可直点清理。"
        },
        {
          id: "game_sleep",
          side: "right",
          anchor: [50, 94],
          box: [42, 84, 56, 14],
          goto: "game_menu",
          gotoLabel: "点击进入小游戏菜单",
          label: "小游戏与手动睡眠",
          gesture: "点击进小游戏",
          detail: "手柄进 2×2 小游戏菜单（统一 ≥60% 过关 + 防误触）；月亮手动关灯睡觉/唤醒；调色盘切换视觉主题。"
        }
      ]
    },
    {
      id: "stats",
      tab: "状态页",
      title: "养成状态页（FOOD / MOOD / 换宠 / SET>）",
      summary: "点右侧 SET> 进系统设置，点底部或顶栏随时返回主房间。",
      screen: "./screens/stats.png",
      callouts: [
        {
          id: "st_hw_left",
          side: "left",
          hardware: "btn_left",
          goto: "main_room",
          gotoLabel: "点击返回主房间",
          label: "顶部左键 · 返回",
          gesture: "点击回主房间",
          detail: "在状态页再按一次顶部左键（或点击屏幕中间/底部空白区域）即可直接回到主房间。"
        },
        {
          id: "st_gen",
          side: "left",
          anchor: [24, 63],
          box: [4, 59, 40, 10],
          label: "代数与存活时长",
          gesture: "只读信息",
          detail: "显示当前第几代（G1）与已陪伴小时数；成年满 120H 会在主房间触发毕业告别与留蛋。"
        },
        {
          id: "st_pet_switch",
          side: "left",
          anchor: [36, 75],
          box: [4, 70, 82, 11],
          label: "免重启切换宠物",
          gesture: "< 左右切换 >",
          detail: "当手表安装了多只社区 .tspr 宠物时，点左右箭头可免重启即时换宠，养成数值与代数完整保留。"
        },
        {
          id: "st_bottom_back",
          side: "left",
          anchor: [28, 90],
          box: [2, 84, 96, 14],
          goto: "main_room",
          gotoLabel: "点击返回主房间",
          label: "底部快捷返回",
          gesture: "点击回主房间",
          detail: "状态页下点击底部区域（或中间空白处）都会直接安全返回主房间，再去投喂、清洁或玩游戏。"
        },
        {
          id: "st_topbar",
          side: "right",
          anchor: [76, 7.5],
          box: [2, 1.5, 96, 12],
          goto: "settings_sys",
          gotoLabel: "点击进入系统设置",
          label: "顶栏快捷进设置",
          gesture: "点击进设置页",
          detail: "在状态页再次点按顶部时钟/爱心栏，可与下方 SET> 一样快捷进入 3 页系统设置。"
        },
        {
          id: "st_bars",
          side: "right",
          anchor: [70, 38],
          box: [3, 17, 94, 41],
          label: "四项核心养成条",
          gesture: "实时监控",
          detail: "自上而下为饱食度（FOOD）、心情（MOOD）、清洁度（CLN）与精力（ENRG），便于精准决定喂饭、清理或玩游戏。"
        },
        {
          id: "st_set",
          side: "right",
          anchor: [76, 63],
          box: [56, 59, 38, 11],
          goto: "settings_sys",
          gotoLabel: "点击进入系统设置",
          label: "SET> 设置入口",
          gesture: "点击进设置页",
          detail: "固定位于状态页右侧，点击进入 3 页分页设置（系统 SYS / 时间 TIME / 玩法 GAME）。"
        }
      ]
    },
    {
      id: "food_menu",
      tab: "食物",
      title: "2×2 分页食物菜单",
      summary: "第 1 页固定 4 种内置食物，社区 .mfd 食物从第 2 页起自动排布；点顶栏或 BACK 返回主房间。",
      screen: "./screens/food_menu.png",
      callouts: [
        {
          id: "page_ind",
          side: "left",
          anchor: [18, 8],
          box: [2, 1.5, 96, 12],
          goto: "main_room",
          gotoLabel: "点击返回主房间",
          label: "顶栏安全退出与页码",
          gesture: "点击回主房间",
          detail: "随时点击顶部时钟栏可安全退回主房间；下方标题行右侧显示当前页与总页数（如 1/2）。"
        },
        {
          id: "meals",
          side: "left",
          anchor: [27, 42],
          box: [4, 27, 45, 53],
          label: "主食列（饭团 / 鸡腿）",
          gesture: "点选立即投喂",
          detail: "高饱食度回复；当宠物饱食度满 100 时会摇头拒吃并显示 FULL!，不会浪费投喂。"
        },
        {
          id: "snacks",
          side: "right",
          anchor: [73, 42],
          box: [51, 27, 45, 53],
          label: "甜品列（饮料 / 蛋糕）",
          gesture: "点选哄开心",
          detail: "侧重提升心情与精力；即使吃饱了，只要心情还没满依然可以喂甜品哄开心。"
        },
        {
          id: "pager",
          side: "right",
          anchor: [50, 90],
          box: [30, 83, 40, 15],
          goto: "main_room",
          gotoLabel: "点击返回主房间",
          label: "翻页与 BACK 返回",
          gesture: "点击回主房间",
          detail: "左右箭头翻看已安装的社区 .mfd 食物插件，点击中间 BACK 返回主房间（三键设备左/右选格、中键确认）。"
        }
      ]
    },
    {
      id: "game_menu",
      tab: "小游戏",
      title: "2×2 小游戏菜单与 MochiVM 沙箱",
      summary: "首格固定内置猜左右，后续自动排布社区 .mgm 沙箱游戏；所有游戏统一 ≥60% 过关并防误触结算。",
      screen: "./screens/game_menu.png",
      callouts: [
        {
          id: "gm_topbar",
          side: "left",
          anchor: [22, 8],
          box: [2, 1.5, 96, 12],
          goto: "main_room",
          gotoLabel: "点击返回主房间",
          label: "顶栏安全退出",
          gesture: "点击回主房间",
          detail: "游戏运行期间顶部 y=0..11 永久归宿主掌控，任何时候点顶栏都能立刻安全退出，绝不会被插件锁死。"
        },
        {
          id: "gm_builtin",
          side: "left",
          anchor: [27, 40],
          box: [4, 27, 45, 26],
          label: "内置猜左右（L / R）",
          gesture: "永久保底内置",
          detail: "5 局 3 胜经典猜方向小游戏，无需外置分区即可游玩；所有游戏统一按 ≥60% 得分触发 WIN! 开心连跳，结算期间屏蔽误触。"
        },
        {
          id: "gm_plugin",
          side: "right",
          anchor: [73, 40],
          box: [51, 27, 45, 26],
          label: "社区 .mgm 沙箱游戏",
          gesture: "MochiVM 熔断护航",
          detail: "最多安装 16 款社区小游戏（如图中接果子 CATCH），运行于指令/像素/15ms 墙钟三重预算沙箱；异常自动熔断标 ERR 不伤主系统。"
        },
        {
          id: "gm_pager",
          side: "right",
          anchor: [50, 90],
          box: [30, 83, 40, 15],
          goto: "main_room",
          gotoLabel: "点击返回主房间",
          label: "翻页与 BACK 返回",
          gesture: "点击回主房间",
          detail: "装满 4 款以上小游戏后可用左右箭头翻页，点击中间 BACK 返回主房间。"
        }
      ]
    },
    {
      id: "settings_sys",
      tab: "系统 1/3",
      title: "系统设置（SYS 1/3：亮度 / 音量 / Wi-Fi）",
      summary: "点 WIFI AP > 可预览门户屏，点右下 > 翻到时间设置 2/3，点 BACK 返回主房间。",
      screen: "./screens/settings_sys.png",
      callouts: [
        {
          id: "brt",
          side: "left",
          anchor: [45, 34],
          box: [4, 27, 92, 15],
          label: "5 档屏幕亮度",
          gesture: "点 - / + 实时调光",
          detail: "12% / 28% / 50% / 75% / 100% 感知曲线亮度，直驱 CO5300 硬件调光，自动写入存档断电不丢。"
        },
        {
          id: "vol",
          side: "left",
          anchor: [45, 52],
          box: [4, 44, 92, 16],
          label: "5 档扬声器音量",
          gesture: "点 - / + 试听调节",
          detail: "0 格完全静音至 4 格最大音量，每次点击播放提示音确认响度。"
        },
        {
          id: "set_back",
          side: "left",
          anchor: [50, 91],
          box: [31, 83, 38, 15],
          goto: "main_room",
          gotoLabel: "点击返回主房间",
          label: "BACK 安全返回",
          gesture: "点击回主房间",
          detail: "亮度与音量调节立即生效并自动存盘，点击底部中间 BACK 随时回到主房间。"
        },
        {
          id: "wifi_ap",
          side: "right",
          anchor: [66, 70],
          box: [4, 62, 92, 16],
          goto: "wifi_sync",
          gotoLabel: "点击预览 Wi-Fi 门户屏",
          label: "开启 Wi-Fi 门户",
          gesture: "点击看门户屏",
          detail: "开启加密热点 MOCHI-AP（或连入家里 Wi-Fi）并生成一次性 4 位 PIN，手机访问即可逛商店、备份存档与 OTA。"
        },
        {
          id: "set_next",
          side: "right",
          anchor: [84, 91],
          box: [72, 83, 24, 15],
          goto: "settings_time",
          gotoLabel: "点击前往时间设置 2/3",
          label: "下一页：时间 2/3",
          gesture: "点击翻到 2/3",
          detail: "点击右下角 > 翻至第 2 页 TIME 设置本地时间与时区。"
        }
      ]
    },
    {
      id: "settings_time",
      tab: "时间 2/3",
      title: "时间与时区设置（TIME 2/3）",
      summary: "支持 ±1 分钟精细调时与整点时区设定；连一次手机 Wi-Fi 门户也会自动同步精准时间。",
      screen: "./screens/settings_time.png",
      callouts: [
        {
          id: "tm_hrmn",
          side: "left",
          anchor: [32, 41],
          box: [4, 27, 92, 26],
          label: "小时与分钟（±1 步进）",
          gesture: "点 < / > 精调",
          detail: "HR 调整 00~23 时，MN 按 1 分钟步进精细调整 00~59 分，便于断网离线校时。"
        },
        {
          id: "tm_tz",
          side: "left",
          anchor: [32, 61],
          box: [4, 54, 92, 13],
          label: "本地时区（TZ）",
          gesture: "点 < / > 切换",
          detail: "PCF85063 硬件 RTC 断电持续走时，搭配本地时区偏移（如 +08 北京时间）精准触发 22:00~07:00 夜间勿扰。"
        },
        {
          id: "tm_prev",
          side: "left",
          anchor: [16, 91],
          box: [4, 83, 24, 15],
          goto: "settings_sys",
          gotoLabel: "点击返回系统设置 1/3",
          label: "上一页：系统 1/3",
          gesture: "点击回 1/3",
          detail: "点击左下角 < 返回第 1 页 SYS 调亮度、音量或开 Wi-Fi。"
        },
        {
          id: "tm_back",
          side: "right",
          anchor: [76, 8],
          box: [2, 1.5, 96, 12],
          goto: "main_room",
          gotoLabel: "点击返回主房间",
          label: "顶栏放弃并返回",
          gesture: "点击回主房间",
          detail: "未点保存直接点顶栏或底部 BACK 会安全退出且不覆盖原时间，彻底防止误触改乱时钟。"
        },
        {
          id: "tm_save",
          side: "right",
          anchor: [66, 74],
          box: [12, 68, 76, 12],
          label: "SAVE TIME 写入 RTC",
          gesture: "修改后亮绿确认",
          detail: "有改动时按钮亮起薄荷绿，点击后一次性写入硬件 RTC 与 NVS 存档。"
        },
        {
          id: "tm_next",
          side: "right",
          anchor: [84, 91],
          box: [72, 83, 24, 15],
          goto: "settings_game",
          gotoLabel: "点击前往玩法设置 3/3",
          label: "下一页：玩法 3/3",
          gesture: "点击翻到 3/3",
          detail: "点击右下角 > 翻至第 3 页 GAME 切换温馨 / 硬核养成模式。"
        }
      ]
    },
    {
      id: "settings_game",
      tab: "玩法 3/3",
      title: "玩法与难度设置（GAME 3/3）",
      summary: "随时在 COZY 温馨模式与 HARD 硬核模式之间切换，点左下 < 回 2/3，点 BACK 回主房间。",
      screen: "./screens/settings_game.png",
      callouts: [
        {
          id: "sg_mode",
          side: "left",
          anchor: [36, 37],
          box: [4, 28, 92, 17],
          label: "COZY / HARD 模式",
          gesture: "点击切换立即生效",
          detail: "COZY 温馨模式（默认）宠物永远不会饿死，适合佛系陪伴；HARD 硬核模式长期疏于照顾会生病离去并化作天使，重现经典电子宠物挑战。"
        },
        {
          id: "sg_prev",
          side: "left",
          anchor: [16, 91],
          box: [4, 83, 24, 15],
          goto: "settings_time",
          gotoLabel: "点击返回时间设置 2/3",
          label: "上一页：时间 2/3",
          gesture: "点击回 2/3",
          detail: "点击左下角 < 回到第 2 页 TIME 调整时间与时区。"
        },
        {
          id: "sg_future",
          side: "right",
          anchor: [66, 62],
          box: [4, 48, 92, 28],
          label: "扩展设置槽位",
          gesture: "后续版本预留",
          detail: "分页架构预留的扩展空间，未来新增提醒/主题/音效开关将直接排布在此，无需改动老习惯。"
        },
        {
          id: "sg_back",
          side: "right",
          anchor: [50, 91],
          box: [31, 83, 38, 15],
          goto: "main_room",
          gotoLabel: "点击返回主房间",
          label: "BACK 返回主房间",
          gesture: "点击回主房间",
          detail: "难度切换即时落盘 NVS，点击中间 BACK 回到主房间继续陪伴宠物。"
        }
      ]
    },
    {
      id: "wifi_sync",
      tab: "Wi-Fi",
      title: "Wi-Fi 门户同步屏（WPA2 热点 + 一次性 PIN）",
      summary: "手机按屏幕密码连热点或同连家里 Wi-Fi，输入 4 位 PIN 即可管理插件、备份存档与 OTA；用完点 EXIT AP 省电。",
      screen: "./screens/wifi_sync.png",
      callouts: [
        {
          id: "wf_status",
          side: "left",
          anchor: [34, 22],
          box: [4, 17, 92, 10],
          label: "连接模式指示",
          gesture: "AP / LAN 自动切换",
          detail: "未配网或户外自动显示 WIFI AP ON 加密热点；配好家里 2.4GHz Wi-Fi 后自动切为 WIFI LAN ON，手机可同时上网逛社区商店。"
        },
        {
          id: "wf_addr",
          side: "left",
          anchor: [34, 40],
          box: [4, 29, 92, 21],
          label: "热点名与门户 IP",
          gesture: "手机浏览器访问",
          detail: "连上 ID:MOCHI-AP（或同处家里 Wi-Fi）后，在手机浏览器地址栏输入屏幕上显示的 IP（如 192.168.4.1）打开管理门户。"
        },
        {
          id: "wf_pw",
          side: "right",
          anchor: [66, 58],
          box: [4, 53, 92, 11],
          label: "WPA2-PSK 热点密码",
          gesture: "每会话随机刷新",
          detail: "纯热点模式下自动生成加密密码 MOCHI<4位PIN>（全大写防歧义），保护手机配网时提交的家里 Wi-Fi 密码不被嗅探。"
        },
        {
          id: "wf_pin",
          side: "right",
          anchor: [66, 70],
          box: [4, 65, 92, 11],
          label: "门户 4 位登录 PIN",
          gesture: "解锁一次全站通行",
          detail: "打开网页后输入这 4 位数字即可解锁全部管理功能（连错 5 次锁定，退出重进即刷新）；增删宠物包时此处还会闪烁提示。"
        },
        {
          id: "wf_exit",
          side: "right",
          anchor: [50, 87],
          box: [12, 79, 76, 15],
          goto: "main_room",
          gotoLabel: "点击退出并返回主房间",
          label: "EXIT AP 彻底关闭 Wi-Fi",
          gesture: "点击回主房间",
          detail: "操作完毕后点击红色 EXIT AP 立即关闭射频并吊销会话令牌，手表恢复超低功耗待机。"
        }
      ]
    }
  ]
};
