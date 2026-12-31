#include "mochi_esp_common/wifi_portal.hpp"
#include "mochi_esp_common/nvs_save_store.hpp"
#include "core/engine/save_backup.hpp"
#include "core/engine/wifi_creds_codec.hpp"

#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "nvs.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <memory>
#include <string>
#include <vector>

namespace tama::esp32 {

namespace {

constexpr const char* TAG = "tama_portal";
constexpr const char* AP_SSID = "MOCHI-AP";
constexpr const char* AP_IP = "192.168.4.1";
constexpr const char* WIFI_NVS_NS = "tama_wifi";
constexpr int MAX_STA_RETRIES = 3;
constexpr size_t MAX_TSPR_UPLOAD_BYTES = 36940u;
constexpr size_t LFS_SAFETY_HEADROOM_BYTES = 32768u;
constexpr size_t LFS_BLOCK_SIZE = 4096u;

// Self-contained mobile web portal served on both LAN STA IP and WPA2-PSK SoftAP http://192.168.4.1/
// Features:
//   - Unified 4-digit watch PIN entry -> 128-bit X-Mochi-Token session (stored in sessionStorage)
//   - Custom HTML confirmation modals for all destructive actions (Captive Portal WebView safe)
//   - Strict separation between same-origin apiFetch() (carries X-Mochi-Token) and storeFetch() (no token, streaming size cap)
//   - Missing-species banner & LittleFS non-destructive mount recovery banner
constexpr const char kPortalHtml[] = R"HTML(<!doctype html>
<html lang="zh-CN"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1"><meta name="theme-color" content="#07090c">
<title>ESP32-MochiBit 管理门户</title>
<style>
:root{color-scheme:dark;--bg:#07090c;--l1:#0e1217;--l2:#131920;--l3:#1a222b;--wl:#05070a;--ln:#222b35;--ln2:#2f3a47;--hi:#ffffff0d;--tx:#e8f0f3;--t2:#98a5b0;--t3:#6b7884;--cy:#52e8f2;--mi:#6cebb2;--au:#ffd65c;--pk:#ff6b9d;--rd:#ff6b7a;--r2:10px;--r3:14px;--mono:ui-monospace,Menlo,Consolas,monospace;--dot:radial-gradient(#52e8f210 1px,#0000 1.5px) 0 0/6px 6px}
*{box-sizing:border-box}html,body{overscroll-behavior-y:contain}html{background:var(--dot),var(--bg)}
body{margin:0 auto;padding:14px;max-width:680px;color:var(--tx);font:14px/1.55 system-ui,-apple-system,sans-serif;font-variant-numeric:tabular-nums}
.card{background:var(--l1);border:1px solid var(--ln);border-radius:var(--r3);padding:16px;margin-bottom:12px;box-shadow:inset 0 1px var(--hi)}
#app-main>.card:first-child{background:var(--dot),#05070a;border-color:var(--ln2)}h1{margin:0 0 2px;font-size:18px;color:var(--cy)}
.card h1::before{content:"";display:inline-block;width:8px;height:8px;margin:0 8px 2px 0;background:var(--mi);box-shadow:0 0 8px var(--mi);animation:led 3s steps(4) infinite alternate}
@keyframes led{to{opacity:.3}}
h2{margin:0 0 8px;font-size:15px}.card h2::before{content:"■ ";color:var(--cy);font-size:10px;vertical-align:2px}
.sub{font-size:12px;color:var(--t2);margin-bottom:10px}.sub b{color:var(--tx)}
code{font:.92em var(--mono);padding:1px 5px;border-radius:4px;background:var(--l3);color:#a8f3f8;overflow-wrap:anywhere}
button{min-height:36px;padding:7px 13px;border:1px solid var(--ln2);border-radius:8px;background:var(--l3);color:var(--tx);font:600 12px/1.2 system-ui,sans-serif;cursor:pointer;box-shadow:inset 0 1px var(--hi),0 1px #000;-webkit-tap-highlight-color:#0000;transition:transform .08s}
button:active{transform:translateY(1px)}button.pri,button.up{box-shadow:inset 0 -2px #0003}
button.pri{background:var(--cy);border-color:var(--cy);color:#03181c}button.up{background:var(--au);border-color:var(--au);color:#241a00}
button.ok{background:#6cebb21a;border-color:#6cebb28c;color:var(--mi)}button.del{background:#ff6b7a1a;border-color:#ff6b7a73;color:var(--rd)}
button:disabled{opacity:.4;cursor:not-allowed;transform:none}:focus-visible{outline:2px solid var(--cy);outline-offset:2px}
.tabs{position:sticky;top:6px;z-index:5;display:flex;gap:4px;padding:4px;margin-bottom:12px;background:var(--l1);border:1px solid var(--ln2);border-radius:var(--r3);box-shadow:0 8px 20px #0009}
.tab,.segb{flex:1;padding:8px 4px;border:0;background:none;box-shadow:none;color:var(--t2);white-space:nowrap}
.tab{min-height:40px;border-radius:var(--r2);font-size:13px}.tab.on{background:var(--cy);color:#03181c;box-shadow:inset 0 -2px #0003}
.pane,.subpane{display:none}.pane.on,.subpane.on{display:block}.seg{display:flex;gap:4px;margin:0 2px 12px;border-bottom:1px solid var(--ln)}
.segb{position:relative;border-radius:0}.segb.on{color:var(--tx)}
.segb.on::after{content:"";position:absolute;inset:auto 20% -1px;height:2px;background:var(--cy)}
.cnt{margin-left:5px;padding:0 5px;border-radius:4px;background:var(--l3);color:var(--t2);font:600 10.5px/16px var(--mono)}
.cnt:empty{display:none}.segb.on .cnt{background:#52e8f21a;color:var(--cy)}
select,[type=text],[type=password],[type=url],[type=file]{width:100%;min-height:42px;padding:9px 12px;border:1px solid var(--ln2);border-radius:var(--r2);background:var(--wl);color:var(--tx);font-size:16px}
[type=text],[type=password],[type=url]{margin-bottom:8px;-webkit-appearance:none}::placeholder{color:var(--t3)}
select:focus,input:focus{outline:0;border-color:var(--cy);box-shadow:0 0 0 3px #52e8f226}
input[type=file]{display:block;margin:0;padding:10px;border-style:dashed;background:var(--dot),var(--wl);color:var(--t2);font-size:12px}
::file-selector-button{margin-right:10px;padding:8px 12px;border:1px solid #52e8f280;border-radius:8px;background:#52e8f21a;color:var(--cy);font:600 13px system-ui}
.inline{display:flex;gap:8px;align-items:center}.inline input{margin:0;flex:1;min-width:0}.inline button{flex:none;min-height:42px}
.row{display:flex;flex-wrap:wrap;justify-content:space-between;align-items:center;gap:10px;padding:10px;margin-bottom:8px;border:1px solid var(--ln);border-radius:var(--r2);background:var(--l2)}
.row.act{border-color:#52e8f28c;background:#52e8f20f;box-shadow:inset 3px 0 var(--cy)}.row>.btns{margin-left:auto}
.pet-left{display:flex;align-items:center;gap:12px;min-width:0;flex:1 1 200px}.pet-left>div{min-width:0}
.thumb{width:52px;height:52px;padding:4px;border:1px solid var(--ln2);border-radius:8px;background:var(--dot),#000;box-shadow:inset 0 2px 8px #000;object-fit:contain;image-rendering:pixelated;flex:none}
.act .thumb{border-color:#52e8f299}.meta{font-size:12px;color:var(--t2);word-break:break-word}
.tag{display:inline-block;margin:4px 4px 0 0;padding:1px 6px;border:1px solid var(--ln2);border-radius:4px;background:var(--l3);color:var(--t2);font-size:11px;line-height:16px}
.tag.up{border-color:#ffd65c73;background:#ffd65c1a;color:var(--au)}.tag.lat{border-color:#6cebb266;background:#6cebb21a;color:var(--mi)}
.tag.up::before,.tag.lat::before{content:"■ "}.btns{display:flex;flex-wrap:wrap;gap:8px;flex-shrink:0}
.banner{padding:10px 12px;margin-bottom:10px;border:1px solid var(--ln);border-left:3px solid var(--t3);border-radius:var(--r2);background:var(--l2);color:var(--t2);font-size:12px;overflow-wrap:anywhere}
.banner.warn{border-left-color:var(--au);background:#ffd65c1a;color:var(--au)}
.banner.good{border-left-color:var(--mi);background:#6cebb21a;color:var(--mi)}
.banner.err{border-left-color:var(--rd);background:#ff6b7a1a;color:#ff9aa5}.banner .btns{margin-top:10px}.banner .btns button{flex:1 1 auto}
#info,#msg,#auth-dev{font:11px/1.6 var(--mono)}#info{margin:4px 0 0}#msg{min-height:18px;margin-top:8px;color:var(--mi);word-break:break-all}
#msg:not(:empty){padding:6px 10px;border:1px solid var(--ln);border-radius:6px;background:#0008}#msg:not(:empty)::before{content:"▸ ";color:var(--cy)}
.mask{position:fixed;inset:0;z-index:900;display:none;padding:18px;overflow-y:auto;background:#030508e6}.mask.on{display:flex}
.box{width:100%;max-width:400px;margin:auto;padding:20px;border:1px solid var(--ln2);border-top:2px solid var(--cy);border-radius:16px;background:var(--l1);box-shadow:0 20px 50px #000b;animation:pop .2s ease-out}
@keyframes pop{from{opacity:0;transform:translateY(10px)}}
#auth-lock .box{text-align:center}#auth-lock h1{margin:10px 0 8px}
#auth-dev{display:inline-block;padding:3px 10px;border:1px solid var(--ln2);border-radius:6px;background:#000}
#auth-dev::before{content:"● ";color:var(--mi)}
#auth-lock svg{display:block;width:48px;height:42px;margin:auto;fill:var(--cy);fill-rule:evenodd;filter:drop-shadow(0 0 8px #52e8f266);animation:bob 1.2s steps(1) infinite}
#auth-lock path+path{fill:var(--pk)}
@keyframes bob{50%{transform:translateY(-3px)}}
input.pin-input{--pc:var(--ln2);display:block;width:252px;height:56px;margin:4px 0 10px calc(50% - 106px);padding:0 0 0 calc(22px - .5ch);border:0;border-radius:0;background:repeating-linear-gradient(90deg,var(--pc) 0 44px,#0000 0 56px) 0 100%/212px 2px no-repeat,repeating-linear-gradient(90deg,#000 0 44px,#0000 0 56px) 0 0/212px 100% no-repeat;font:700 26px var(--mono);letter-spacing:calc(56px - 1ch);color:var(--cy);caret-color:var(--cy)}
input.pin-input:focus{--pc:var(--cy);box-shadow:none}#btn-auth-go{width:100%;min-height:46px;font-size:14px}
#cfm-modal .box{border-top-color:var(--au)}#cfm-title{margin:0 0 8px;color:var(--au)}
#cfm-title::before{content:"!";margin-right:8px;padding:0 7px;border-radius:4px;background:var(--au);color:#241a00}
#cfm-body{margin-bottom:16px;color:var(--tx);font-size:13px;white-space:pre-line}#cfm-modal button{flex:1;min-height:42px}
#ota-mtitle{margin:0 0 8px;color:var(--cy)}
.bar{height:14px;padding:2px;margin:8px 0;border:1px solid var(--ln2);border-radius:5px;background:repeating-linear-gradient(90deg,#10242a 0 6px,#0000 0 8px) content-box,#000}
.bar>div{height:100%;background:repeating-linear-gradient(90deg,var(--cy) 0 6px,#0000 0 8px);filter:drop-shadow(0 0 3px #52e8f299);transition:width .15s}
@media(prefers-reduced-motion:reduce){*,::before{animation:none!important;transition:none!important}}
</style></head><body>

<div id="auth-lock" class="mask on" style="z-index:950">
  <div class="box">
    <svg viewBox="0 0 8 7" aria-hidden=true><path d="M2 0h4v1h1v1h1v4H7v1H1V6H0V2h1V1h1zm0 3v1h1V3zm3 0v1h1V3z"/><path d="M1 4h1v1H1zm5 0h1v1H6z"/></svg>
    <h1>ESP32-MochiBit 安全解锁</h1>
    <div class="sub" id="auth-dev">正在读取设备信息...</div>
    <div id="auth-err" class="banner warn" style="display:none"></div>
    <div class="sub" style="margin-bottom:6px">请输入手表屏幕显示的 4 位安全 PIN（解锁一次即可访问全部功能）：</div>
    <input id="auth-pin" class="pin-input" type="text" inputmode="numeric" maxlength="4" autocomplete="off" placeholder="0000">
    <div class="btns" style="margin-top:8px">
      <button class="pri" id="btn-auth-go">解锁进入管理门户</button>
    </div>
    <div class="sub" style="margin:10px 0 0">提示：每次重新打开手表 Wi-Fi 门户都会刷新 PIN 与热点密码（退出即失效）。</div>
  </div>
</div>

<div id="cfm-modal" class="mask" style="z-index:980">
  <div class="box">
    <h2 id="cfm-title">请确认操作</h2>
    <div id="cfm-body" class="sub"></div>
    <div class="btns">
      <button id="cfm-cancel">取消</button>
      <button class="pri" id="cfm-ok">确认继续</button>
    </div>
  </div>
</div>

<div id="ota-lock" class="mask" style="z-index:999">
  <div class="box">
    <h2 id="ota-mtitle">正在空中升级固件，请勿刷新或关闭页面</h2>
    <div class="sub" id="ota-mst">准备中...</div>
    <div class="bar">
      <div id="ota-mbar" style="width:0%"></div>
    </div>
    <div class="sub" style="margin:0">安全提示：若意外断网或关闭页面，手表会自动丢弃半成品并保留旧版本，不会变砖。</div>
    <div class="btns" style="margin-top:12px;display:none" id="ota-mdone">
      <button class="pri" id="btn-ota-mclose">关闭提示</button>
    </div>
  </div>
</div>

<div id="app-main" style="display:none">
<div class="card">
  <h1>ESP32-MochiBit 管理门户</h1>
  <div class="sub" id="info">连接中...</div>
  <div id="msg"></div>
</div>

<div id="storage-banner" class="banner err" style="display:none"></div>
<div id="missing-banner" class="banner warn" style="display:none"></div>

<div class="tabs">
  <button class="tab on" data-t="mine">本机管理</button>
  <button class="tab" data-t="store">社区商店</button>
  <button class="tab" data-t="ota">系统维护</button>
  <button class="tab" data-t="wifi">Wi-Fi</button>
</div>

<div id="p-mine" class="pane on">
  <div class="seg" data-g="mine">
    <button class="segb on" data-g="mine" data-s="pet">宠物<span class="cnt" id="cnt-pet"></span></button>
    <button class="segb" data-g="mine" data-s="food">食物<span class="cnt" id="cnt-food"></span></button>
    <button class="segb" data-g="mine" data-s="game">小游戏<span class="cnt" id="cnt-game"></span></button>
  </div>
  <div id="sp-mine-pet" class="subpane on">
    <div class="card">
      <h2>已安装宠物</h2>
      <div id="list"></div>
    </div>
    <div class="card">
      <h2>本地导入宠物</h2>
      <div class="sub">上传 <b>.tspr</b>（4帧/12帧，文件名限 1~15 位小写英文/数字/_/-）或单张 PNG/JPG（自动转 32×32 4帧）</div>
      <input id="fi" type="file" accept=".tspr,image/png,image/jpeg,image/webp">
    </div>
  </div>
  <div id="sp-mine-food" class="subpane">
    <div class="card">
      <h2>已安装食物（.mfd 插件）</h2>
      <div class="sub">内置 4 种食物（饭团/饮料/鸡腿/蛋糕）永久保留在第 1 页不可删；外置 <b>.mfd</b> 自动追加到食物菜单第 2..N 页。</div>
      <div id="food-list"></div>
    </div>
    <div class="card">
      <h2>本地导入食物</h2>
      <div class="sub">上传 <b>.mfd</b> 食物包（≤ 2 KB，文件名 1~15 位小写英文/数字/_/-）</div>
      <input id="food-fi" type="file" accept=".mfd">
    </div>
  </div>
  <div id="sp-mine-game" class="subpane">
    <div class="card">
      <h2>已安装小游戏（.mgm 沙箱插件）</h2>
      <div class="sub">内置「猜左右 L / R」永久保留在第 1 格不可删；外置 <b>.mgm</b> 运行在指令/像素/15ms 沙箱中，若触发熔断可在此查看原因并删除。</div>
      <div id="game-list"></div>
    </div>
    <div class="card">
      <h2>本地导入小游戏</h2>
      <div class="sub">上传 <b>.mgm</b> 字节码小游戏（≤ 8 KB，文件名 1~15 位小写英文/数字/_/-）</div>
      <input id="game-fi" type="file" accept=".mgm">
    </div>
  </div>
</div>

<div id="p-store" class="pane">
  <div class="seg" data-g="store">
    <button class="segb on" data-g="store" data-s="pet">宠物</button>
    <button class="segb" data-g="store" data-s="food">食物</button>
    <button class="segb" data-g="store" data-s="game">小游戏</button>
  </div>
  <div class="card">
    <h2 id="store-title">社区宠物商店（Topic: <code>esp32-mochibit-pet</code>）</h2>
    <div id="store-net" class="banner" style="display:none"></div>
    <div class="inline" style="margin-bottom:8px">
      <input id="q" type="text" placeholder="搜索宠物名 / 作者 / 标签...">
      <button class="pri" id="btn-refresh">刷新商店</button>
    </div>
    <div class="sub">或按仓库直装（支持 GitHub / Forgejo 完整地址或 <code>owner/repo</code>，自动识别宠物/食物/小游戏）：</div>
    <div class="inline" style="margin-bottom:10px">
      <input id="repo-in" type="text" placeholder="m0eak/ESP32-MochiBit-Pet-Shiba 或完整 URL">
      <button id="btn-repo">拉取仓库</button>
    </div>
    <div id="store-list"><div class="sub">点击「刷新商店」或等待加载...</div></div>
  </div>
  <div class="card">
    <h2>商店数据源（全部分类共用：GitHub / Forgejo / 索引 URL）</h2>
    <div class="sub">只需配置一次，宠物/食物/小游戏自动按对应 Topic（<code>esp32-mochibit-pet/food/game</code>）拉取；也支持本地 Forgejo 或统一 <code>registry.json</code>。</div>
    <div style="margin-bottom:8px">
      <select id="reg-mode">
        <option value="github">GitHub 公开商店（按分类自动扫 Topic）</option>
        <option value="forgejo">Forgejo / Gitea 站点（填站点根地址）</option>
        <option value="registry">自定义索引 URL（统一 registry.json）</option>
      </select>
    </div>
    <div class="inline">
      <input id="reg-url" type="url" placeholder="Forgejo 地址如 http://192.168.x.x:3333 或索引 URL">
      <button id="btn-reg-save">保存并刷新</button>
    </div>
  </div>
</div>

<div id="p-ota" class="pane">
  <div class="seg" data-g="sys">
    <button class="segb on" data-g="sys" data-s="ota">固件升级 (OTA)</button>
    <button class="segb" data-g="sys" data-s="save">存档备份 (.msav)</button>
  </div>
  <div id="sp-sys-ota" class="subpane on">
    <div class="card">
      <h2>设备信息与空中升级（Web OTA）</h2>
      <div id="ota-info" class="banner">读取设备信息...</div>
      <div id="ota-bar-wrap" style="display:none;margin-bottom:10px">
        <div class="sub" id="ota-st">准备上传...</div>
        <div class="bar">
          <div id="ota-bar" style="width:0%"></div>
        </div>
      </div>
    </div>
    <div class="card">
      <h2>方式 1：在线检查更新（零服务器静态源）</h2>
      <div class="sub">默认指向官方 GitHub Pages 更新源；也可临时改填本地测试源（如 <code>http://192.168.x.x:8765/ota/latest.json</code>）。</div>
      <div class="inline" style="margin-bottom:8px">
        <input id="ota-url" type="url" placeholder="https://m0eak.github.io/ESP32-MochiBit/ota/latest.json">
        <button class="pri" id="btn-ota-chk">检查更新</button>
      </div>
      <div class="btns" style="margin-bottom:8px">
        <button id="btn-ota-reset">恢复默认源</button>
      </div>
      <div id="ota-remote"></div>
    </div>
    <div class="card">
      <h2>方式 2：离线选择本地 <code>*_app.bin</code> 空中升级</h2>
      <div class="sub">纯热点 <b>MOCHI-AP</b> 离线状态也可升级。设备写入前会强校验板型与镜像头，自动拦截 <code>0x0 full.bin</code> 与其他开发板固件，升级全程 100% 保留存档与宠物。</div>
      <input id="ota-fi" type="file" accept=".bin">
      <div class="btns" style="margin-top:8px">
        <button class="pri" id="btn-ota-local" disabled>上传并空中升级</button>
      </div>
    </div>
  </div>
  <div id="sp-sys-save" class="subpane">
    <div class="card">
      <h2>存档备份与恢复（.msav）</h2>
      <div class="sub">导出 92 字节版本化养成存档（不含 Wi-Fi 密码与 PIN），可用于换板迁移或全盘重刷前备份。若原宠物包未安装，将保留物种意图并在重装同名宠物后自动无损切回。</div>
      <div class="btns" style="margin-bottom:10px">
        <button class="pri" id="btn-save-exp">导出存档（.msav）</button>
      </div>
      <input id="save-fi" type="file" accept=".msav">
      <div class="btns" style="margin-top:8px">
        <button id="btn-save-imp" disabled>导入并恢复存档</button>
      </div>
      <div class="sub" id="save-st" style="margin-top:6px"></div>
    </div>
  </div>
</div>

<div id="p-wifi" class="pane">
  <div class="card">
    <h2>连接家里 Wi-Fi（逛社区与在线升级必备）</h2>
    <div id="wifi-st" class="banner">读取中...</div>
    <div class="sub">ESP32-S3 仅支持 <b>2.4GHz</b> Wi-Fi。可点击下方直接扫描附近可用的 2.4G 网络点选，或手动输入名称；连接成功后手机连同一 Wi-Fi 访问手表局域网 IP 即可逛社区与一键 OTA。</div>
    <div class="btns" style="margin-bottom:8px">
      <button class="pri" id="btn-wscan">扫描附近 2.4GHz Wi-Fi</button>
    </div>
    <div id="wifi-scan-list" style="margin-bottom:10px"></div>
    <input id="w-ssid" type="text" maxlength="32" placeholder="家里 2.4GHz Wi-Fi 名称 (SSID)">
    <input id="w-pass" type="password" maxlength="64" placeholder="Wi-Fi 密码（无密码留空）">
    <div class="btns">
      <button class="pri" id="btn-wsave">保存并连接</button>
      <button class="del" id="btn-wclr">忘记 Wi-Fi</button>
    </div>
  </div>
</div>
</div>

<script>
const $=id=>document.getElementById(id);
const msg=t=>{const el=$("msg");if(el)el.textContent=t;};
const lsGet=k=>{try{return localStorage.getItem(k)||"";}catch(e){return "";}};
const lsSet=(k,v)=>{try{localStorage.setItem(k,v);}catch(e){}};
const ssGet=k=>{try{return sessionStorage.getItem(k)||"";}catch(e){return "";}};
const ssSet=(k,v)=>{try{if(v)sessionStorage.setItem(k,v);else sessionStorage.removeItem(k);}catch(e){}};
const TOKEN_KEY="mochibit_portal_token";
const REG_KEY="mochibit_registry_url";
const REG_MODE_KEY="mochibit_store_mode";
const OTA_KEY="mochibit_ota_manifest_url";
let authToken=ssGet(TOKEN_KEY),unlocked=false,timeSynced=false;
let installedIds=new Set(),installedFoodIds=new Set(),installedGameIds=new Set(),curActiveId="mochi",curDesiredId="mochi";
let installedPetCrc=new Map(),installedFoodCrc=new Map(),installedGameCrc=new Map();
let storeCat="pet",storeCache={pet:[],food:[],game:[]},storeLoaded={pet:false,food:false,game:false},storeGen=0,catSeq={pet:0,food:0,game:0};
let wifiTimer=null,otaPollTimer=null,otaInfoInFlight=false,otaInfo=null,authStatus=null,otaBusy=false,localOtaFile=null,saveBusy=false,localSaveFile=null;

function esc(s){return String(s||"").replace(/[&<>"']/g,c=>({"&":"&amp;","<":"&lt;",">":"&gt;",'"':"&quot;","'":"&#39;"}[c]));}

function showConfirmModal(title,body,okText,danger){
  return new Promise(resolve=>{
    $("cfm-title").textContent=title||"请确认操作";
    $("cfm-title").style.color=danger?"#ff909b":"#f2cc60";
    $("cfm-body").textContent=body||"";
    const okBtn=$("cfm-ok"),cBtn=$("cfm-cancel");
    okBtn.textContent=okText||"确认继续";
    okBtn.className=danger?"del":"pri";
    const done=v=>{
      $("cfm-modal").classList.remove("on");
      okBtn.onclick=null;cBtn.onclick=null;
      resolve(v);
    };
    okBtn.onclick=()=>done(true);
    cBtn.onclick=()=>done(false);
    $("cfm-modal").classList.add("on");
  });
}

function showAuthLock(errText){
  unlocked=false;
  authToken="";
  ssSet(TOKEN_KEY,"");
  timeSynced=false;
  if(wifiTimer){clearInterval(wifiTimer);wifiTimer=null;}
  if(otaPollTimer){clearTimeout(otaPollTimer);otaPollTimer=null;}
  $("app-main").style.display="none";
  $("auth-lock").classList.add("on");
  const errEl=$("auth-err");
  if(errText){errEl.textContent=errText;errEl.style.display="block";}
  else{errEl.style.display="none";}
  $("auth-pin").value="";
  setTimeout(()=>{try{$("auth-pin").focus();}catch(e){}},50);
}

// Same-origin authenticated API fetch: ONLY accepts relative /api/... paths and attaches X-Mochi-Token.
async function apiFetch(path,opts){
  if(typeof path!=="string"||!path.startsWith("/api/"))throw new Error("invalid api path");
  const init=Object.assign({cache:"no-store"},opts||{});
  const method=String(init.method||"GET").toUpperCase();
  if(method!=="GET"&&(otaBusy||(otaInfo&&otaInfo.ota_busy))){
    throw new Error("固件升级进行中，已暂停所有写入操作");
  }
  const hdrs=new Headers(init.headers||{});
  if(authToken)hdrs.set("X-Mochi-Token",authToken);
  init.headers=hdrs;
  const r=await fetch(path,init);
  if(r.status===401){
    showAuthLock("会话已失效或手表重启了 Wi-Fi 门户，请重新输入屏幕 4 位 PIN");
    throw new Error("未解锁或会话已失效");
  }
  return r;
}

// Public non-authenticated fetch for /api/info (used on lock screen & OTA reboot reconnect polling).
async function fetchPublicInfo(ms){
  const ac=new AbortController();
  const tm=setTimeout(()=>ac.abort(),ms||3500);
  try{
    const r=await fetch("/api/info",{cache:"no-store",signal:ac.signal});
    if(!r.ok)throw new Error(`HTTP ${r.status}`);
    return await r.json();
  }finally{
    clearTimeout(tm);
  }
}

function isHttpUrl(u){return typeof u==="string"&&/^https?:\/\//i.test(u.trim());}

// External community store / manifest fetch: NEVER sends X-Mochi-Token, rejects non-HTTP(S) URLs,
// enforces streaming byte cap and keeps AbortController timeout armed across the ENTIRE body read!
async function storeFetch(url,opts){
  if(!isHttpUrl(url))throw new Error("非法的远端 URL 协议");
  const cfg=opts||{};
  const maxBytes=cfg.maxBytes||65536;
  const timeoutMs=cfg.timeoutMs||9000;
  const ac=new AbortController();
  const tm=setTimeout(()=>ac.abort(),timeoutMs);
  try{
    const r=await fetch(url,{signal:ac.signal,credentials:"omit",cache:"no-store"});
    if(!r.ok)throw new Error(`HTTP ${r.status}`);
    const clRaw=r.headers.get("Content-Length");
    if(clRaw!==null&&/^\d+$/.test(clRaw.trim())&&Number(clRaw)>maxBytes){
      ac.abort();
      throw new Error(`远端文件过大（超过 ${Math.ceil(maxBytes/1024)} KB 上限）`);
    }
    let bytes;
    if(r.body&&r.body.getReader){
      const reader=r.body.getReader();
      const chunks=[];let total=0;
      while(true){
        const part=await reader.read();if(part.done)break;
        total+=part.value.byteLength;
        if(total>maxBytes){ac.abort();throw new Error(`下载超过 ${Math.ceil(maxBytes/1024)} KB 上限`);}
        chunks.push(part.value);
      }
      bytes=new Uint8Array(total);
      let off=0;for(const c of chunks){bytes.set(c,off);off+=c.byteLength;}
    }else{
      bytes=new Uint8Array(await r.arrayBuffer());
      if(bytes.byteLength>maxBytes)throw new Error(`下载超过 ${Math.ceil(maxBytes/1024)} KB 上限`);
    }
    if(cfg.asJson){
      const txt=new TextDecoder("utf-8").decode(bytes);
      return JSON.parse(txt);
    }
    return bytes;
  }finally{
    clearTimeout(tm);
  }
}

async function fetchDual(urls,asJson,validateFn,maxBytes){
  let lastErr;
  for(const u of [...new Set(urls.filter(Boolean))]){
    try{
      const val=await storeFetch(u,{asJson,maxBytes:maxBytes||(asJson?65536:36940),timeoutMs:9000});
      if(validateFn&&!(await validateFn(val)))throw new Error("校验未通过，尝试备用源");
      return val;
    }catch(e){lastErr=e;}
  }
  throw lastErr||new Error("network failed");
}

window.addEventListener("beforeunload",e=>{
  if(!otaBusy)return;
  e.preventDefault();
  e.returnValue="";
});
window.addEventListener("keydown",e=>{
  if(!otaBusy)return;
  if(e.key==="F5"||((e.ctrlKey||e.metaKey)&&e.key.toLowerCase()==="r")){
    e.preventDefault();
    msg("固件升级进行中，已拦截页面刷新快捷键");
  }
});

async function onUnlocked(){
  unlocked=true;
  $("auth-lock").classList.remove("on");
  $("app-main").style.display="block";
  if(!timeSynced){
    timeSynced=true;
    syncTime();
  }
  await loadPets();
  await loadFoods();
  await loadGames();
}

async function submitUnlock(){
  const pin=($("auth-pin").value||"").trim();
  const errEl=$("auth-err");
  if(!/^\d{4}$/.test(pin)){
    errEl.textContent="请输入完整的 4 位数字 PIN";errEl.style.display="block";
    $("auth-pin").focus();return;
  }
  const btn=$("btn-auth-go");
  btn.disabled=true;btn.textContent="校验中...";
  errEl.style.display="none";
  try{
    const r=await fetch("/api/auth/unlock",{method:"POST",cache:"no-store",headers:{"Content-Type":"application/json"},body:JSON.stringify({pin})});
    const txt=await r.text();
    let d={};try{d=JSON.parse(txt);}catch(e){}
    if(!r.ok||!d.token){
      errEl.textContent=d.error||txt||`解锁失败 (HTTP ${r.status})`;
      errEl.style.display="block";
      if(r.status===429||d.locked){
        $("auth-pin").disabled=true;btn.disabled=true;btn.textContent="已锁定（请手表重开热点）";
        return;
      }
      $("auth-pin").select();
      return;
    }
    authToken=d.token;
    ssSet(TOKEN_KEY,authToken);
    await onUnlocked();
  }catch(e){
    errEl.textContent=`连接失败：${e.message||e}`;errEl.style.display="block";
  }finally{
    if(!$("auth-pin").disabled){btn.disabled=false;btn.textContent="解锁进入管理门户";}
  }
}

$("btn-auth-go").onclick=submitUnlock;
$("auth-pin").addEventListener("keydown",e=>{if(e.key==="Enter")submitUnlock();});

async function bootPortal(){
  try{
    otaInfo=await fetchPublicInfo(3500);
    $("auth-dev").textContent=`设备：${otaInfo.board_id||"ESP32-MochiBit"} · 固件 v${otaInfo.version||"?"}（槽位 ${otaInfo.running_slot||"?"}）`;
  }catch(e){
    $("auth-dev").textContent="已连接手表门户，请输入屏幕 4 位 PIN";
  }
  // Always validate an existing session token BEFORE applying pin_locked UI so an already-unlocked
  // client is not locked out by another device failing PIN attempts on home LAN.
  if(authToken){
    try{
      const r=await fetch("/api/auth/status",{cache:"no-store",headers:{"X-Mochi-Token":authToken}});
      if(r.ok){
        authStatus=await r.json();
        await onUnlocked();
        return;
      }
      authToken="";ssSet(TOKEN_KEY,"");
    }catch(e){}
  }
  if(otaInfo&&otaInfo.pin_locked){
    $("auth-err").textContent="错误次数过多已锁定，请在手表退出并重新打开 Wi-Fi 门户刷新 PIN。";
    $("auth-err").style.display="block";
    $("auth-pin").disabled=true;
    $("btn-auth-go").disabled=true;
    $("btn-auth-go").textContent="已锁定（请手表重开热点）";
    return;
  }
  showAuthLock("");
}

function switchSub(g,s){
  if(otaBusy||!unlocked)return;
  document.querySelectorAll(`.segb[data-g="${g}"]`).forEach(x=>x.classList.toggle("on",x.dataset.s===s));
  if(g==="store"){
    setStoreCat(s);
    return;
  }
  document.querySelectorAll(`[id^="sp-${g}-"]`).forEach(x=>x.classList.toggle("on",x.id===`sp-${g}-${s}`));
}
function openTab(t,sub){
  if(otaBusy||!unlocked)return;
  document.querySelectorAll(".tab").forEach(x=>x.classList.toggle("on",x.dataset.t===t));
  document.querySelectorAll(".pane").forEach(x=>x.classList.toggle("on",x.id==="p-"+t));
  if(sub)switchSub(t==="ota"?"sys":t,sub);
  else if(t==="store"&&!storeLoaded[storeCat])loadStore(storeCat);
  if(t==="ota")loadOtaInfo();
  if(t==="wifi")loadWifiStatus();
}
document.querySelectorAll(".tab").forEach(b=>b.onclick=()=>openTab(b.dataset.t));
document.querySelectorAll(".segb").forEach(b=>b.onclick=()=>switchSub(b.dataset.g,b.dataset.s));

async function syncTime(){
  try{
    const body=JSON.stringify({epoch_sec:Math.floor(Date.now()/1000),tz_offset_min:-new Date().getTimezoneOffset()});
    const r=await apiFetch("/api/time",{method:"POST",headers:{"Content-Type":"application/json"},body});
    if(r.ok)msg("已自动校准手表时间与时区");
  }catch(e){}
}

async function loadPets(){
  const r=await apiFetch("/api/pets");
  if(!r.ok)throw new Error(`HTTP ${r.status}`);
  const d=await r.json();
  curActiveId=d.active||"mochi";
  curDesiredId=d.desired_id||curActiveId;
  installedIds=new Set((d.pets||[]).map(p=>p.id));
  installedPetCrc=new Map((d.pets||[]).filter(p=>!p.built_in&&p.crc32).map(p=>[p.id,String(p.crc32).toLowerCase()]));
  if($("cnt-pet"))$("cnt-pet").textContent=String(d.pets.length);
  const freeKb=Math.max(0,Math.floor(((d.total_bytes||0)-(d.used_bytes||0))/1024));
  $("info").textContent=d.storage_ok
    ? `已安装 ${d.pets.length} 只宠物 · LittleFS 剩余 ${freeKb} KB`
    : `已安装 ${d.pets.length} 只宠物 · 存储处于只读降级模式`;

  const sb=$("storage-banner");
  if(d.storage_needs_format||!d.storage_ok){
    sb.style.display="block";
    sb.innerHTML=`<b>存储分区挂载异常（安全保护模式）</b><br>手表未自动擦除你的分区，当前以内置 MOCHI 安全运行。若需恢复外置插件写入，请手动确认格式化 LittleFS 分区（不影响 NVS 养成存档与 Wi-Fi）：<div class="btns" style="margin-top:8px"><button class="del" id="btn-fmt-lfs">格式化修复存储</button></div>`;
    $("btn-fmt-lfs").onclick=async()=>{
      const yes=await showConfirmModal(
        "确认格式化 LittleFS 存储？",
        "该操作将清空手表 /pets 分区中的全部外置宠物/插件文件并重建文件系统。\n\n你的 NVS 养成存档与家里 Wi-Fi 配置不会被删除。",
        "确认格式化修复",true
      );
      if(!yes)return;
      try{
        const fr=await apiFetch("/api/storage/format",{method:"POST"});
        const ft=await fr.text();
        msg(fr.ok?"存储分区已格式化修复，可重新安装宠物、食物与小游戏！":`格式化失败：${ft}`);
        await loadPets();
        await loadFoods();
        await loadGames();
      }catch(e){msg(`格式化失败：${e.message||e}`);}
    };
  }else{
    sb.style.display="none";
  }

async function confirmKeepMochi(){
  const yes=await showConfirmModal(
    "确认永久改用内置 MOCHI？",
    `当前存档保留的原物种意图是 "${curDesiredId}"。\n确认后将清除缺失标记并把存档物种永久改为内置 MOCHI。`,
    "确认改用 MOCHI",false
  );
  if(!yes)return;
  const rr=await apiFetch("/api/pets/mochi/select",{method:"POST"});
  msg(rr.ok?"已永久切换为内置 MOCHI":"切换失败");loadPets();
}
function findMissingPetInStore(targetId){
  if(!targetId||otaBusy||!unlocked)return;
  $("q").value=targetId;
  openTab("store","pet");
  if(storeLoaded.pet)renderStore();
  msg(`已在社区商店筛选 "${targetId}"，请核对预览图与来源仓库后点击「一键安装」`);
}

  const mb=$("missing-banner");
  if(d.missing_species){
    mb.style.display="block";
    mb.innerHTML=`<div>当前存档原物种为 <code>${esc(curDesiredId)}</code>（本机未安装该宠物包，暂用内置 <b>MOCHI</b> 替身显示，养成进度完整保留）。重装同名包后将自动无损切回：</div><div class="btns" style="margin-top:8px"><button class="pri" id="btn-miss-store">去商店找 ${esc(curDesiredId)} 安装 →</button><button id="btn-miss-mochi">永久切回 MOCHI</button></div>`;
    $("btn-miss-store").onclick=()=>findMissingPetInStore(curDesiredId);
    $("btn-miss-mochi").onclick=confirmKeepMochi;
  }else{
    mb.style.display="none";
  }

  const box=$("list");box.innerHTML="";
  for(const p of d.pets){
    const isAct=(p.id===curActiveId);
    const isFallbackMochi=(p.id==="mochi"&&d.missing_species);
    const div=document.createElement("div");
    div.className="row"+(isAct?" act":"");
    const left=document.createElement("div");
    left.innerHTML=`<b>${esc(p.name)}</b> <span class="meta">(${esc(p.id)})</span><div class="meta">${p.built_in?"固件内置保底":"LittleFS 外置"} · ${p.width}×${p.height} · ${p.frames}帧${isFallbackMochi?" · 替身渲染中":""}</div>`;
    const acts=document.createElement("div");acts.className="btns";
    const bSel=document.createElement("button");
    if(isFallbackMochi){
      bSel.className="pri";
      bSel.textContent="永久切回 MOCHI";
      bSel.onclick=confirmKeepMochi;
    }else if(isAct){
      bSel.className="ok";bSel.textContent="当前使用";
    }else{
      bSel.textContent="切换";
      bSel.onclick=async()=>{
        const rr=await apiFetch(`/api/pets/${p.id}/select`,{method:"POST"});
        msg(rr.ok?`已切换为 ${p.name}`:"切换失败");loadPets();
      };
    }
    acts.appendChild(bSel);
    if(!p.built_in){
      const bDel=document.createElement("button");bDel.className="del";bDel.textContent="删除";
      bDel.onclick=async()=>{
        const affectingActive=(p.id===curActiveId||p.id===curDesiredId);
        const detail=affectingActive
          ? `确认从手表删除当前在养宠物 ${p.name} (${p.id})？\n\n删除后手表会自动切回内置 MOCHI（养成数值不变）。`
          : `确认从手表删除宠物包 ${p.name} (${p.id})？`;
        const yes=await showConfirmModal("确认删除宠物包？",detail,"确认删除",true);
        if(!yes)return;
        const rr=await apiFetch(`/api/pets/${p.id}`,{method:"DELETE"});
        msg(rr.ok?`已删除 ${p.name}`:"删除失败");loadPets();
      };
      acts.appendChild(bDel);
    }
    div.append(left,acts);box.appendChild(div);
  }
  if(storeCat==="pet"&&storeCache.pet.length)renderStore();
}

async function loadFoods(){
  const box=$("food-list");
  if(!box)return;
  try{
    const r=await apiFetch("/api/foods");
    if(!r.ok)throw new Error(`HTTP ${r.status}`);
    const d=await r.json();
    const list=Array.isArray(d.foods)?d.foods:[];
    installedFoodIds=new Set(list.map(f=>f.id));
    installedFoodCrc=new Map(list.filter(f=>!f.built_in&&f.crc32).map(f=>[f.id,String(f.crc32).toLowerCase()]));
    if($("cnt-food"))$("cnt-food").textContent=String(list.length);
    box.innerHTML="";
    for(const f of list){
      const row=document.createElement("div");row.className="row";
      const left=document.createElement("div");
      const catTag=f.category==="snack"?"甜品":"主食";
      const gains=`饥饿+${f.hunger_gain} 心情+${f.happy_gain}`+(f.energy_gain>0?` 精力+${f.energy_gain}`:"");
      left.innerHTML=`<b>${esc(f.label)}</b> <span class="meta">(${esc(f.id)})</span> <span class="tag">${catTag}</span><div class="meta">${f.built_in?"固件内置保底":"LittleFS 外置"} · ${gains} · ${f.width}×${f.height} · ${f.frames}帧</div>`;
      const acts=document.createElement("div");acts.className="btns";
      if(f.built_in){
        const b=document.createElement("button");b.className="ok";b.disabled=true;b.textContent="内置保底";
        acts.appendChild(b);
      }else{
        const bDel=document.createElement("button");bDel.className="del";bDel.textContent="删除";
        bDel.onclick=async()=>{
          const yes=await showConfirmModal("确认删除食物插件？",`确认从手表删除食物 ${f.label} (${f.id})？\n不影响养成存档与内置 4 种食物。`,"确认删除",true);
          if(!yes)return;
          const rr=await apiFetch(`/api/foods/${f.id}`,{method:"DELETE"});
          msg(rr.ok?`已删除食物 ${f.label}`:"删除食物失败");
          loadFoods();
        };
        acts.appendChild(bDel);
      }
      row.append(left,acts);box.appendChild(row);
    }
    if(storeCat==="food"&&storeCache.food.length)renderStore();
  }catch(e){
    box.innerHTML=`<div class="sub">读取食物列表失败：${esc(e.message||e)}</div>`;
  }
}

async function sendFoodBytes(id,bytes,dispName,allowOverwrite){
  const ov=allowOverwrite?"?overwrite=1":"";
  msg(`上传 /pets/foods/${id}.mfd (${bytes.length} B)...`);
  const r=await apiFetch(`/api/foods/${id}${ov}`,{method:"PUT",headers:{"Content-Type":"application/octet-stream"},body:bytes});
  const t=await r.text();
  if(r.ok){
    msg(`已安装食物 ${dispName||id} (${id})，可在手表食物菜单第 2..N 页投喂！`);
    await loadFoods();
    await loadPets();
    return true;
  }
  if(r.status===409&&!allowOverwrite){
    let j={};try{j=JSON.parse(t);}catch(e){}
    if(j.exists){
      await loadFoods();
      const yes=await showConfirmModal("确认覆盖已有食物插件？",`手表已存在食物 "${j.id||id}"。\n继续上传将覆盖原文件。`,"确认覆盖",false);
      if(!yes){msg("已取消覆盖食物");return false;}
      return await sendFoodBytes(id,bytes,dispName,true);
    }
  }
  msg(`拒绝导入食物：${t}`);
  return false;
}

$("food-fi").onchange=async e=>{
  const f=e.target.files[0];e.target.value="";if(!f)return;
  if(!/\.mfd$/i.test(f.name)){msg("请选择 .mfd 格式食物插件文件");return;}
  const stem=f.name.replace(/\.mfd$/i,"").toLowerCase();
  if(!/^[a-z0-9_-]{1,15}$/.test(stem)){msg("文件名不合规：请改成 1~15 位小写英文/数字/_/-");return;}
  if(stem==="rice"||stem==="drink"||stem==="meat"||stem==="cake"){msg("rice/drink/meat/cake 为固件内置保留 ID，请换一个文件名");return;}
  if(f.size<24||f.size>2048){msg("食物包体积必须在 24~2048 字节之间");return;}
  let allowOv=false;
  if(installedFoodIds.has(stem)){
    const yes=await showConfirmModal("确认覆盖已有食物插件？",`手表已存在同名食物 "${stem}"。\n继续上传将覆盖原文件。`,"确认覆盖",false);
    if(!yes)return;
    allowOv=true;
  }
  try{
    const bytes=new Uint8Array(await f.arrayBuffer());
    if(!isValidMfdPack(bytes)){msg("文件不合法（非合法 MFD1 食物插件）");return;}
    await sendFoodBytes(stem,bytes,stem.toUpperCase(),allowOv);
  }catch(err){
    msg(`上传食物失败：${err.message||err}`);
  }
};

async function loadGames(){
  const box=$("game-list");
  if(!box)return;
  try{
    const r=await apiFetch("/api/games");
    if(!r.ok)throw new Error(`HTTP ${r.status}`);
    const d=await r.json();
    const list=Array.isArray(d.games)?d.games:[];
    installedGameIds=new Set(list.map(g=>g.id));
    installedGameCrc=new Map(list.filter(g=>!g.built_in&&g.crc32).map(g=>[g.id,String(g.crc32).toLowerCase()]));
    if($("cnt-game"))$("cnt-game").textContent=String(list.length);
    box.innerHTML="";
    for(const g of list){
      const row=document.createElement("div");row.className="row";
      const left=document.createElement("div");
      const errTag=g.faulted?` <span class="tag" style="background:rgba(255,86,102,.22);color:#ff909b">已熔断: ${esc(g.fault_reason||"fault")}</span>`:"";
      const desc=g.built_in?"固件内置保底 · 原生 C++":`MochiVM 沙箱 · ${g.sprites}精灵 · ${g.code_size}B 字节码`;
      left.innerHTML=`<b>${esc(g.label)}</b> <span class="meta">(${esc(g.id)})</span>${errTag}<div class="meta">${desc}</div>`;
      const acts=document.createElement("div");acts.className="btns";
      if(g.built_in){
        const b=document.createElement("button");b.className="ok";b.disabled=true;b.textContent="内置保底";
        acts.appendChild(b);
      }else{
        const bDel=document.createElement("button");bDel.className="del";bDel.textContent="删除";
        bDel.onclick=async()=>{
          const yes=await showConfirmModal("确认删除小游戏插件？",`确认从手表删除小游戏 ${g.label} (${g.id})？\n不影响养成存档与内置猜左右。`,"确认删除",true);
          if(!yes)return;
          const rr=await apiFetch(`/api/games/${g.id}`,{method:"DELETE"});
          msg(rr.ok?`已删除小游戏 ${g.label}`:"删除小游戏失败");
          loadGames();
        };
        acts.appendChild(bDel);
      }
      row.append(left,acts);box.appendChild(row);
    }
    if(storeCat==="game"&&storeCache.game.length)renderStore();
  }catch(e){
    box.innerHTML=`<div class="sub">读取小游戏列表失败：${esc(e.message||e)}</div>`;
  }
}

async function sendGameBytes(id,bytes,dispName,allowOverwrite){
  const ov=allowOverwrite?"?overwrite=1":"";
  msg(`上传 /pets/games/${id}.mgm (${bytes.length} B)...`);
  const r=await apiFetch(`/api/games/${id}${ov}`,{method:"PUT",headers:{"Content-Type":"application/octet-stream"},body:bytes});
  const t=await r.text();
  if(r.ok){
    msg(`已安装小游戏 ${dispName||id} (${id})，可在手表小游戏菜单立即试玩！`);
    await loadGames();
    await loadPets();
    return true;
  }
  if(r.status===409&&!allowOverwrite){
    let j={};try{j=JSON.parse(t);}catch(e){}
    if(j.exists){
      await loadGames();
      const yes=await showConfirmModal("确认覆盖已有小游戏？",`手表已存在小游戏 "${j.id||id}"。\n继续上传将覆盖原文件并重置异常熔断状态。`,"确认覆盖",false);
      if(!yes){msg("已取消覆盖小游戏");return false;}
      return await sendGameBytes(id,bytes,dispName,true);
    }
  }
  msg(`拒绝导入小游戏：${t}`);
  return false;
}

$("game-fi").onchange=async e=>{
  const f=e.target.files[0];e.target.value="";if(!f)return;
  if(!/\.mgm$/i.test(f.name)){msg("请选择 .mgm 格式小游戏插件文件");return;}
  const stem=f.name.replace(/\.mgm$/i,"").toLowerCase();
  if(!/^[a-z0-9_-]{1,15}$/.test(stem)){msg("文件名不合规：请改成 1~15 位小写英文/数字/_/-");return;}
  if(stem==="guess_lr"){msg("guess_lr 为固件内置保留 ID，请换一个文件名");return;}
  if(f.size<32||f.size>8192){msg("小游戏体积必须在 32~8192 字节之间");return;}
  let allowOv=false;
  if(installedGameIds.has(stem)){
    const yes=await showConfirmModal("确认覆盖已有小游戏？",`手表已存在同名小游戏 "${stem}"。\n继续上传将覆盖原文件并重置异常熔断状态。`,"确认覆盖",false);
    if(!yes)return;
    allowOv=true;
  }
  try{
    const bytes=new Uint8Array(await f.arrayBuffer());
    if(!isValidMgmPack(bytes)){msg("文件不合法（非合法 MGM1 小游戏插件）");return;}
    await sendGameBytes(stem,bytes,stem.toUpperCase(),allowOv);
  }catch(err){
    msg(`上传小游戏失败：${err.message||err}`);
  }
};

function rgb565(r,g,b){return((r&0xF8)<<8)|((g&0xFC)<<3)|(b>>3);}
function imgToTspr(img){
  const W=32,H=32,c=document.createElement("canvas");c.width=W;c.height=H;
  const ctx=c.getContext("2d");ctx.imageSmoothingEnabled=false;
  const s=Math.min(W/img.width,H/img.height),dw=Math.max(1,Math.round(img.width*s)),dh=Math.max(1,Math.round(img.height*s));
  ctx.drawImage(img,Math.floor((W-dw)/2),H-dh,dw,dh);
  const d=ctx.getImageData(0,0,W,H).data,fg=new Uint8Array(W*H);
  const br=d[0],bg=d[1],bb=d[2],ba=d[3];
  for(let p=0;p<W*H;p++){
    const a=d[p*4+3];if(a<90)continue;
    if(ba>=90&&Math.hypot(d[p*4]-br,d[p*4+1]-bg,d[p*4+2]-bb)<44)continue;
    fg[p]=1;
  }
  const bins=new Map();
  for(let p=0;p<W*H;p++){
    if(!fg[p])continue;
    const r=d[p*4],g=d[p*4+1],b=d[p*4+2],k=((r>>4)<<8)|((g>>4)<<4)|(b>>4);
    const it=bins.get(k)||{r:0,g:0,b:0,n:0};it.r+=r;it.g+=g;it.b+=b;it.n++;bins.set(k,it);
  }
  const pal=[[0,0,0]];
  for(const it of [...bins.values()].sort((a,b)=>b.n-a.n)){
    if(pal.length>=8)break;
    const cr=Math.round(it.r/it.n),cg=Math.round(it.g/it.n),cb=Math.round(it.b/it.n);
    if(!pal.slice(1).some(q=>Math.hypot(cr-q[0],cg-q[1],cb-q[2])<36))pal.push([cr,cg,cb]);
  }
  if(pal.length<2)return null;
  const f0=new Uint8Array(W*H);
  for(let p=0;p<W*H;p++){
    if(!fg[p])continue;
    let bi=1,bd=1e9;
    for(let i=1;i<pal.length;i++){const dd=Math.hypot(d[p*4]-pal[i][0],d[p*4+1]-pal[i][1],d[p*4+2]-pal[i][2]);if(dd<bd){bd=dd;bi=i;}}
    f0[p]=bi;
  }
  const f1=new Uint8Array(W*H),f2=f0.slice(),f3=new Uint8Array(W*H);
  for(let y=0;y<H;y++)for(let x=0;x<W;x++){
    if(y+1<H)f1[y*W+x]=f0[(y+1)*W+x];
    if(y>=2)f3[y*W+x]=f0[Math.floor((y-2)*(H/(H-2)))*W+x];
  }
  const out=new Uint8Array(12+pal.length*2+4*W*H),dv=new DataView(out.buffer);
  out.set([84,83,80,82],0);dv.setUint16(4,W,true);dv.setUint16(6,H,true);
  out[8]=4;out[9]=4;out[10]=pal.length;out[11]=0;
  for(let i=0;i<pal.length;i++)dv.setUint16(12+i*2,rgb565(pal[i][0],pal[i][1],pal[i][2]),true);
  let off=12+pal.length*2;for(const f of[f0,f1,f2,f3]){out.set(f,off);off+=W*H;}
  return out;
}

async function sendBytes(id,bytes,dispName,allowOverwrite){
  const nm=(dispName||id.toUpperCase()).slice(0,15);
  const ov=allowOverwrite?"&overwrite=1":"";
  msg(`上传 /pets/${id}.tspr (${(bytes.length/1024).toFixed(1)}KB)...`);
  const r=await apiFetch(`/api/pets/${id}?name=${encodeURIComponent(nm)}${ov}`,{method:"PUT",body:bytes});
  const t=await r.text();
  if(r.ok){
    let j={};try{j=JSON.parse(t);}catch(e){}
    msg(j.auto_restored
      ? `已重装 ${nm} (${id})，并自动无损恢复为你存档中的原宠物！`
      : `已安装 ${nm} (${id}) 到宠物库（当前宠物不变，可在「本机管理 → 宠物」手动切换）`);
    await loadPets();
    return true;
  }
  if(r.status===409&&!allowOverwrite){
    let j={};try{j=JSON.parse(t);}catch(e){}
    if(j.exists){
      await loadPets();
      const targetId=j.id||id;
      const yes=await showConfirmModal(
        "确认覆盖已有宠物包？",
        `手表已存在 ID 为 "${targetId}" 的宠物包（可能刚被其他入口安装）。\n继续上传将覆盖现有文件。`,
        "确认覆盖安装",false
      );
      if(!yes){msg("已取消覆盖安装");return false;}
      return await sendBytes(id,bytes,dispName,true);
    }
  }
  msg(`拒绝导入：${t}`);
  return false;
}

$("fi").onchange=async e=>{
  const f=e.target.files[0];e.target.value="";if(!f)return;
  const isT=/\.tspr$/i.test(f.name);
  const stem=f.name.replace(/\.(tspr|png|jpe?g|webp)$/i,"").toLowerCase();
  if(!/^[a-z0-9_-]{1,15}$/.test(stem)){msg("文件名不合规：请改成 1~15 位小写英文/数字/_/-");return;}
  const effId=(stem==="mochi")?"mochi_ext":stem;
  let allowOv=false;
  if(installedIds.has(effId)){
    const yes=await showConfirmModal("确认覆盖已有宠物包？",`手表已存在同名宠物 "${effId}"。\n继续上传将覆盖原文件。`,"确认覆盖",false);
    if(!yes)return;
    allowOv=true;
  }
  if(isT){
    if(f.size>36940){msg("文件超出 36,940 字节上限");return;}
    sendBytes(effId,new Uint8Array(await f.arrayBuffer()),stem.toUpperCase(),allowOv);
  }else{
    const url=URL.createObjectURL(f),im=new Image();
    im.onload=()=>{URL.revokeObjectURL(url);const b=imgToTspr(im);if(!b)msg("图片为空白或全透明");else sendBytes(effId,b,stem.toUpperCase(),allowOv);};
    im.onerror=()=>{URL.revokeObjectURL(url);msg("图片读取失败");};
    im.src=url;
  }
};

function sanitizeRel(p){
  if(!p||typeof p!=="string")return null;
  const s=p.trim().replace(/\\/g,"/");
  if(s.startsWith("/")||s.includes("://")||s.split("/").includes(".."))return null;
  return s;
}
function ghUrls(repo,branch,rel){
  const b=encodeURIComponent(branch||"main");
  const p=rel.split("/").map(encodeURIComponent).join("/");
  return {
    cdn:`https://cdn.jsdelivr.net/gh/${repo}@${b}/${p}`,
    raw:`https://raw.githubusercontent.com/${repo}/${b}/${p}`
  };
}
function inferLegacyStoreMode(u){
  if(!u)return "github";
  try{
    const pu=new URL(u);
    const p=(pu.pathname||"").replace(/\/+$/,"");
    if(/\.json$/i.test(p))return "registry";
    if(p===""&&!/^(www\.)?github\.com$/i.test(pu.hostname))return "forgejo";
  }catch(e){}
  return "registry";
}
function getStoreSource(){
  const url=(lsGet(REG_KEY)||"").trim();
  const savedMode=(lsGet(REG_MODE_KEY)||"").trim();
  let mode=savedMode||inferLegacyStoreMode(url);
  if(mode!=="github"&&mode!=="forgejo"&&mode!=="registry")mode=inferLegacyStoreMode(url);
  if(mode!=="github"&&!url)mode="github";
  return {mode,url};
}
function forgejoUrls(base,repo,branch,rel){
  const cb=base.replace(/\/+$/,"");
  const b=encodeURIComponent(branch||"main");
  const p=rel.split("/").map(encodeURIComponent).join("/");
  const raw=`${cb}/api/v1/repos/${repo}/raw/${p}?ref=${b}`;
  return {cdn:raw,raw};
}
function isValidTsprPack(b){
  if(!b||b.length<12||b.length>36940||b[0]!==84||b[1]!==83||b[2]!==80||b[3]!==82)return false;
  const dv=new DataView(b.buffer,b.byteOffset,b.byteLength);
  const w=dv.getUint16(4,true),h=dv.getUint16(6,true),f=b[8],p=b[10];
  if(w<1||w>48||h<1||h>48||(f!==4&&f!==12)||p<2||p>32)return false;
  if(b.length!==12+p*2+f*w*h)return false;
  const off=12+p*2,fp=w*h;
  for(let fi=0;fi<f;fi++){
    let nz=false;
    for(let i=0;i<fp;i++){const v=b[off+fi*fp+i];if(v>=p)return false;if(v>0)nz=true;}
    if(!nz)return false;
  }
  return true;
}
let _crcTab=null;
function crc32Parts(parts){
  if(!_crcTab){
    _crcTab=new Uint32Array(256);
    for(let i=0;i<256;i++){let c=i;for(let k=0;k<8;k++)c=(c&1)?(0xedb88320^(c>>>1)):(c>>>1);_crcTab[i]=c>>>0;}
  }
  let c=0xffffffff;
  for(const p of parts){for(let i=0;i<p.length;i++)c=_crcTab[(c^p[i])&255]^(c>>>8);}
  return (c^0xffffffff)>>>0;
}
function crc32Hex(b){return crc32Parts([b]).toString(16).padStart(8,"0");}
async function matchSha256IfAvail(b,hex){
  if(!hex||!/^[0-9a-f]{64}$/i.test(hex)||!(window.crypto&&crypto.subtle))return true;
  try{
    const d=new Uint8Array(await crypto.subtle.digest("SHA-256",b));
    let s="";for(let i=0;i<d.length;i++)s+=d[i].toString(16).padStart(2,"0");
    return s===hex.toLowerCase();
  }catch(e){return true;}
}
function isValidMfdPack(b){
  if(!b||b.length<24||b.length>2048||b[0]!==77||b[1]!==70||b[2]!==68||b[3]!==49)return false;
  if(b[4]!==1||b[5]>1||b[6]>40||b[7]>25||b[8]>15||(b[6]+b[7]+b[8])===0)return false;
  const w=b[9],h=b[10],f=b[11],p=b[12];
  if(w<8||w>16||h<8||h>16||f<1||f>3||p<2||p>16||b[13]!==0)return false;
  if(b.length!==24+p*2+f*w*h)return false;
  const dv=new DataView(b.buffer,b.byteOffset,b.byteLength);
  if(crc32Parts([b.subarray(0,20),b.subarray(24)])!==dv.getUint32(20,true))return false;
  const off=24+p*2,fp=w*h;
  for(let fi=0;fi<f;fi++){
    let nz=false;
    for(let i=0;i<fp;i++){const v=b[off+fi*fp+i];if(v>=p)return false;if(v>0)nz=true;}
    if(!nz)return false;
  }
  return true;
}
function isValidMgmPack(b){
  if(!b||b.length<32||b.length>8192||b[0]!==77||b[1]!==71||b[2]!==77||b[3]!==49)return false;
  if(b[4]!==1||b[5]!==1||(b[6]&~1)!==0||b[7]>8||b[8]<2||b[8]>32||b[9]<8||b[9]>16||b[10]<8||b[10]>16||b[11]!==0)return false;
  const dv=new DataView(b.buffer,b.byteOffset,b.byteLength);
  const codeSz=dv.getUint16(16,true),constSz=dv.getUint16(18,true),sprSz=dv.getUint16(26,true);
  if(codeSz<1||codeSz>3072||constSz>512||sprSz>3584)return false;
  if(b.length!==32+b[8]*2+b[9]*b[10]+b[7]*4+sprSz+constSz+codeSz)return false;
  return crc32Parts([b.subarray(0,28),b.subarray(32)])===dv.getUint32(28,true);
}

const STORE_CATS={
  pet:{label:"宠物",topic:"esp32-mochibit-pet",mf:"mochi-pet.json",arr:"pets",bin:"tspr",ext:".tspr",maxB:36940,phQ:"搜索宠物名 / 作者 / 标签...",phRepo:"m0eak/ESP32-MochiBit-Pet-Shiba 或完整 URL",reserved:new Set(["mochi"]),check:isValidTsprPack,hasId:id=>installedIds.has(id),getCrc:id=>installedPetCrc.get(id)||"",upload:sendBytes},
  food:{label:"食物",topic:"esp32-mochibit-food",mf:"mochi-food.json",arr:"foods",bin:"mfd",ext:".mfd",maxB:2048,phQ:"搜索食物名 / 作者 / 标签...",phRepo:"m0eak/ESP32-MochiBit-Food-Ramen 或完整 URL",reserved:new Set(["rice","drink","meat","cake"]),check:isValidMfdPack,hasId:id=>installedFoodIds.has(id),getCrc:id=>installedFoodCrc.get(id)||"",upload:sendFoodBytes},
  game:{label:"小游戏",topic:"esp32-mochibit-game",mf:"mochi-game.json",arr:"games",bin:"mgm",ext:".mgm",maxB:8192,phQ:"搜索小游戏名 / 作者 / 标签...",phRepo:"m0eak/ESP32-MochiBit-Game-Catch 或完整 URL",reserved:new Set(["guess_lr"]),check:isValidMgmPack,hasId:id=>installedGameIds.has(id),getCrc:id=>installedGameCrc.get(id)||"",upload:sendGameBytes}
};
const STORE_ORDER=["pet","food","game"];

function setStoreCat(k){
  if(!STORE_CATS[k])k="pet";
  storeCat=k;
  const c=STORE_CATS[k];
  $("store-title").innerHTML=`社区${c.label}商店（Topic: <code>${c.topic}</code>）`;
  $("q").placeholder=c.phQ;
  $("repo-in").placeholder=c.phRepo;
  $("store-net").style.display="none";
  if(storeLoaded[k])renderStore();
  else loadStore(k);
}

function normalizeRepoManifest(catKey,manifest,repo,branch,stars,owner,forgejoBase){
  if(!manifest||typeof manifest!=="object")return [];
  if(manifest.schema_version!==undefined&&manifest.schema_version!==1)return [];
  const c=STORE_CATS[catKey];
  const list=Array.isArray(manifest[c.arr])?manifest[c.arr]:[manifest];
  const out=[];
  for(const it of list){
    if(!it||typeof it!=="object")continue;
    const id=String(it.id||"").trim().toLowerCase();
    const binRel=sanitizeRel(it[c.bin]);
    if(!/^[a-z0-9_-]{1,15}$/.test(id)||c.reserved.has(id)||!binRel||!binRel.toLowerCase().endsWith(c.ext))continue;
    const bu=forgejoBase?forgejoUrls(forgejoBase,repo,branch,binRel):ghUrls(repo,branch,binRel);
    const prev=sanitizeRel(it.preview);
    const pu=prev?(forgejoBase?forgejoUrls(forgejoBase,repo,branch,prev):ghUrls(repo,branch,prev)):{cdn:"",raw:""};
    const frNum=Number(it.frames),stNum=Number(stars);
    out.push({
      kind:catKey,id,
      name:String(it.name||it.label||id.toUpperCase()).trim().slice(0,15),
      author:String(it.author||manifest.author||owner||"").trim(),
      version:String(it.version||manifest.version||"").trim().slice(0,24),
      description:String(it.description||"").trim(),
      tags:Array.isArray(it.tags)?it.tags:[],
      frames:(catKey==="pet"&&(frNum===4||frNum===12))?frNum:(catKey==="food"&&frNum>=1&&frNum<=3?Math.floor(frNum):0),
      category:it.category||"",
      hunger_gain:Number(it.hunger_gain)||0,
      happy_gain:Number(it.happy_gain)||0,
      energy_gain:Number(it.energy_gain)||0,
      stars:(Number.isFinite(stNum)&&stNum>0)?Math.floor(stNum):0,
      repo,
      bin_cdn_url:bu.cdn,bin_url:bu.raw,
      preview_cdn_url:pu.cdn,preview_url:pu.raw
    });
  }
  return out;
}

function normalizeRegistryItems(catKey,reg){
  const c=STORE_CATS[catKey];
  const arr=reg&&Array.isArray(reg[c.arr])?reg[c.arr]:[];
  const out=[];
  for(const it of arr){
    if(!it||typeof it!=="object")continue;
    const id=String(it.id||"").trim().toLowerCase();
    if(!/^[a-z0-9_-]{1,15}$/.test(id)||c.reserved.has(id))continue;
    const rawU=it[c.bin+"_url"]||it.bin_url||"";
    const cdnU=it[c.bin+"_cdn_url"]||it.bin_cdn_url||rawU;
    if(!isHttpUrl(rawU)&&!isHttpUrl(cdnU))continue;
    const pCdn=isHttpUrl(it.preview_cdn_url)?it.preview_cdn_url:"";
    const pRaw=isHttpUrl(it.preview_url)?it.preview_url:"";
    out.push({
      kind:catKey,id,
      name:String(it.name||it.label||id.toUpperCase()).trim().slice(0,15),
      author:String(it.author||"").trim(),
      version:String(it.version||"").trim().slice(0,24),
      description:String(it.description||"").trim(),
      tags:Array.isArray(it.tags)?it.tags:[],
      frames:Number(it.frames)||0,
      category:it.category||"",
      hunger_gain:Number(it.hunger_gain)||0,
      happy_gain:Number(it.happy_gain)||0,
      energy_gain:Number(it.energy_gain)||0,
      stars:Number(it.stars)||0,
      crc32:typeof it.crc32==="string"&&/^[0-9a-f]{8}$/i.test(it.crc32.trim())?it.crc32.trim().toLowerCase():"",
      sha256:typeof it.sha256==="string"&&/^[0-9a-f]{64}$/i.test(it.sha256.trim())?it.sha256.trim().toLowerCase():"",
      repo:String(it.repo||"").trim(),
      bin_cdn_url:isHttpUrl(cdnU)?cdnU:rawU,
      bin_url:isHttpUrl(rawU)?rawU:cdnU,
      preview_cdn_url:pCdn,preview_url:pRaw
    });
  }
  return out;
}

async function fetchRepoItems(repoStr,preferCat){
  let rawIn=repoStr.trim().replace(/\.git$/i,"").replace(/\/+$/,"");
  let forgejoBase="";
  let repo=rawIn;
  const fullUrlM=rawIn.match(/^(https?:\/\/.+)\/([A-Za-z0-9_.-]+\/[A-Za-z0-9_.-]+)$/i);
  if(fullUrlM){
    if(/^https?:\/\/(www\.)?github\.com$/i.test(fullUrlM[1])){
      repo=fullUrlM[2];
    }else{
      forgejoBase=fullUrlM[1].replace(/\/+$/,"");
      repo=fullUrlM[2];
    }
  }else{
    repo=rawIn.replace(/^https?:\/\/github\.com\//i,"");
    const src=getStoreSource();
    if(src.mode==="forgejo"&&src.url)forgejoBase=src.url.replace(/\/+$/,"");
  }
  if(!/^[A-Za-z0-9_.-]+\/[A-Za-z0-9_.-]+$/.test(repo))throw new Error("仓库格式应为 owner/repo 或完整 Forgejo/GitHub 仓库 URL");
  let branch="main",stars=0,owner=repo.split("/")[0];
  try{
    const apiUrl=forgejoBase?`${forgejoBase}/api/v1/repos/${repo}`:`https://api.github.com/repos/${repo}`;
    const meta=await fetchDual([apiUrl],true,null,65536);
    if(meta.default_branch)branch=meta.default_branch;
    stars=meta.stars_count||meta.stargazers_count||0;
  }catch(e){}
  const tryOrder=[preferCat||storeCat,...STORE_ORDER.filter(k=>k!==(preferCat||storeCat))];
  const branches=branch==="master"?["master","main"]:[branch,"master"];
  let lastErr=null;
  for(const ck of tryOrder){
    const c=STORE_CATS[ck];
    for(const br of branches){
      try{
        const mu=forgejoBase?forgejoUrls(forgejoBase,repo,br,c.mf):ghUrls(repo,br,c.mf);
        const manifest=await fetchDual([mu.cdn,mu.raw],true,null,65536);
        const items=normalizeRepoManifest(ck,manifest,repo,br,stars,owner,forgejoBase);
        if(items.length)return {kind:ck,items};
      }catch(e){lastErr=e;}
    }
  }
  throw lastErr||new Error("未在仓库找到合法的 mochi-pet / mochi-food / mochi-game.json");
}

async function probeInstalledUpdates(ck){
  if(otaBusy||(otaInfo&&otaInfo.ota_busy))return;
  const c=STORE_CATS[ck];if(!c)return;
  const gen=storeGen,seq=catSeq[ck];
  const todo=(storeCache[ck]||[]).filter(p=>{
    if(!p||p.crc32||p._probed||p._probing)return false;
    const eid=String(p.id||"").toLowerCase().replace(/[^a-z0-9_-]/g,"").slice(0,15);
    return !!(eid&&c.getCrc(eid));
  }).slice(0,8);
  if(!todo.length)return;
  let changed=false;
  for(const p of todo)p._probing=true;
  const runOne=async p=>{
    try{
      if(gen!==storeGen||seq!==catSeq[ck]||otaBusy||(otaInfo&&otaInfo.ota_busy))return;
      const b=await fetchDual([p.bin_cdn_url,p.bin_url],false,async x=>c.check(x)&&(await matchSha256IfAvail(x,p.sha256)),c.maxB);
      p.crc32=crc32Hex(b);
      changed=true;
    }catch(e){}finally{p._probing=false;p._probed=true;}
  };
  let idx=0;
  const workers=Array.from({length:Math.min(3,todo.length)},async()=>{
    while(idx<todo.length){const it=todo[idx++];await runOne(it);}
  });
  await Promise.all(workers);
  if(changed&&gen===storeGen&&seq===catSeq[ck]&&storeCat===ck)renderStore();
}

function renderStore(){
  const ck=storeCat,c=STORE_CATS[ck],items=storeCache[ck]||[];
  const box=$("store-list"),q=($("q").value||"").trim().toLowerCase();
  const wantMissId=(ck==="pet"&&curDesiredId&&curDesiredId!==curActiveId)?curDesiredId:"";
  const filtered=items.filter(p=>!q||`${p.id} ${p.name} ${p.author} ${p.description} ${(p.tags||[]).join(" ")} ${p.repo||""}`.toLowerCase().includes(q));
  if(wantMissId){
    filtered.sort((a,b)=>{
      const am=String(a.id||"").toLowerCase()===wantMissId?1:0;
      const bm=String(b.id||"").toLowerCase()===wantMissId?1:0;
      return bm-am;
    });
  }
  if(!filtered.length){
    box.innerHTML=`<div class="sub">暂无匹配的社区${c.label}（给仓库打上 Topic <code>${c.topic}</code> 即可出现在这里，或用上方「拉取仓库」直装）</div>`;
    return;
  }
  box.innerHTML="";
  let needProbe=false;
  for(const p of filtered){
    const row=document.createElement("div");row.className="row";
    const left=document.createElement("div");left.className="pet-left";
    if(isHttpUrl(p.preview_cdn_url)||isHttpUrl(p.preview_url)){
      const img=document.createElement("img");img.className="thumb";img.alt=p.name;
      img.src=isHttpUrl(p.preview_cdn_url)?p.preview_cdn_url:p.preview_url;
      img.onerror=()=>{if(isHttpUrl(p.preview_url)&&img.src!==p.preview_url)img.src=p.preview_url;};
      left.appendChild(img);
    }
    const effId=String(p.id||"").toLowerCase().replace(/[^a-z0-9_-]/g,"").slice(0,15);
    const has=c.hasId(effId);
    const localCrc=has?c.getCrc(effId):"";
    if(has&&localCrc&&!p.crc32&&!p._probed&&!p._probing)needProbe=true;
    const isUpgrade=!!(has&&localCrc&&p.crc32&&p.crc32!==localCrc);
    const isLatest=!!(has&&localCrc&&p.crc32&&p.crc32===localCrc);
    const isMissMatch=!!(wantMissId&&effId===wantMissId&&!has);
    if(isMissMatch)row.className="row act";

    const info=document.createElement("div");
    const stateTag=isMissMatch?`<span class="tag up">原存档匹配</span>`:(isUpgrade?`<span class="tag up">有新版本</span>`:(isLatest?`<span class="tag lat">已是最新</span>`:""));
    const tagsHtml=stateTag+(p.tags||[]).slice(0,4).map(t=>`<span class="tag">${esc(t)}</span>`).join("");
    const frN=Number(p.frames),stN=Number(p.stars);
    let extra="";
    if(p.version)extra+=` · v${p.version}`;
    if(ck==="pet"&&Number.isFinite(frN)&&frN>0)extra+=` · ${Math.floor(frN)}帧`;
    else if(ck==="food"){
      const catTag=p.category==="snack"?"甜品":"主食";
      const gTxt=(p.hunger_gain||p.happy_gain||p.energy_gain)?` · 饱+${p.hunger_gain} 心+${p.happy_gain}${p.energy_gain?` 精+${p.energy_gain}`:""}`:"";
      extra+=` · ${catTag}${gTxt}`;
    }else if(ck==="game"){extra+=" · MochiVM 沙箱";}
    const stTxt=(Number.isFinite(stN)&&stN>0)?` · ★${Math.floor(stN)}`:"";
    info.innerHTML=`<b>${esc(p.name)}</b> <span class="meta">(${esc(p.id)}) · by ${esc(p.author||"community")}${esc(extra)}${esc(stTxt)}</span><div class="meta">${esc(p.description||p.repo||"")}</div><div>${tagsHtml}</div>`;
    left.appendChild(info);
    const acts=document.createElement("div");acts.className="btns";
    const btn=document.createElement("button");
    btn.className=isUpgrade?"up":(has?"ok":"pri");
    btn.textContent=isUpgrade?"升级插件 ↑":(isLatest?"已是最新 ✓":(has?"覆盖安装":"一键安装"));
    btn.onclick=async()=>{
      if(otaBusy||(otaInfo&&otaInfo.ota_busy)){msg("固件升级进行中，已暂停安装");return;}
      if(!effId||c.reserved.has(effId)){msg("社区条目 ID 非法或为内置保留 ID，已取消安装");return;}
      let allowOv=false;
      if(c.hasId(effId)){
        const curCrc=c.getCrc(effId);
        const upNow=!!(curCrc&&p.crc32&&p.crc32!==curCrc);
        const latNow=!!(curCrc&&p.crc32&&p.crc32===curCrc);
        const title=upNow?`确认升级${c.label}？`:(latNow?`已是最新，确认重装${c.label}？`:`确认覆盖已有${c.label}？`);
        const detail=upNow
          ? `检测到商店有更新版本的 "${effId}"${p.version?` (v${p.version})`:""}。\n本机 CRC: ${curCrc} → 商店 CRC: ${p.crc32}\n来源仓库：${p.repo||"社区商店"}\n继续将升级替换手表上的旧版本。`
          : (latNow
              ? `手表上的 "${effId}" 与商店最新版本完全一致（CRC: ${curCrc}）。\n来源仓库：${p.repo||"社区商店"}\n确认后将重新写入一次。`
              : `手表已安装 ID 为 "${effId}" 的${c.label}包。\n来源仓库：${p.repo||"社区商店"}\n继续将用该仓库版本覆盖现有文件。`);
        const yes=await showConfirmModal(title,detail,upNow?"确认升级":(latNow?"确认重装":"确认覆盖安装"),false);
        if(!yes)return;
        allowOv=true;
      }
      if(otaBusy||(otaInfo&&otaInfo.ota_busy)){msg("固件升级进行中，已暂停安装");return;}
      btn.disabled=true;btn.textContent="下载中...";
      try{
        const bytes=await fetchDual([p.bin_cdn_url,p.bin_url],false,async b=>c.check(b)&&(await matchSha256IfAvail(b,p.sha256)),c.maxB);
        p.crc32=crc32Hex(bytes);p._probed=true;
        if(otaBusy||(otaInfo&&otaInfo.ota_busy))throw new Error("固件升级进行中，已暂停安装");
        await c.upload(effId,bytes,p.name,allowOv);
      }catch(err){
        msg(`社区安装失败：${err.message||err}`);
      }finally{btn.disabled=false;if(storeCat===ck)renderStore();}
    };
    acts.appendChild(btn);row.append(left,acts);box.appendChild(row);
  }
  if(needProbe)probeInstalledUpdates(ck);
}

async function loadStore(catKey){
  const ck=STORE_CATS[catKey]?catKey:storeCat;
  const c=STORE_CATS[ck];
  const gen=storeGen,seq=++catSeq[ck];
  const net=$("store-net"),box=$("store-list");
  net.style.display="none";
  box.innerHTML=`<div class="sub">正在拉取社区${c.label}列表...</div>`;
  const src=getStoreSource();
  const useForgejo=(src.mode==="forgejo");
  try{
    let items=[];
    if(useForgejo){
      const base=src.url.replace(/\/+$/,"");
      const url=`${base}/api/v1/repos/search?topic=true&q=${encodeURIComponent(c.topic)}&limit=30`;
      const data=await fetchDual([url],true,null,131072);
      const repos=(data&&Array.isArray(data.data)?data.data:[]).filter(r=>r&&!r.archived&&!r.fork&&!r.private);
      const all=[];
      await Promise.all(repos.map(async r=>{
        try{
          const br=r.default_branch||"main";
          const mu=forgejoUrls(base,r.full_name,br,c.mf);
          const mf=await fetchDual([mu.raw],true,null,65536);
          all.push(...normalizeRepoManifest(ck,mf,r.full_name,br,r.stars_count||0,(r.owner&&(r.owner.login||r.owner.username))||"",base));
        }catch(e){}
      }));
      items=all;
    }else if(src.mode==="registry"&&src.url){
      const reg=await fetchDual([src.url],true,null,1048576);
      items=normalizeRegistryItems(ck,reg);
    }else{
      const url=`https://api.github.com/search/repositories?q=${encodeURIComponent(`topic:${c.topic} archived:false fork:false`)}&sort=stars&order=desc&per_page=30`;
      const data=await fetchDual([url],true,null,131072);
      const repos=data.items||[];
      const all=[];
      await Promise.all(repos.map(async r=>{
        try{
          const mu=ghUrls(r.full_name,r.default_branch||"main",c.mf);
          const mf=await fetchDual([mu.cdn,mu.raw],true,null,65536);
          all.push(...normalizeRepoManifest(ck,mf,r.full_name,r.default_branch||"main",r.stargazers_count||0,(r.owner&&r.owner.login)||""));
        }catch(e){}
      }));
      items=all;
    }
    if(gen!==storeGen||seq!==catSeq[ck])return;
    storeCache[ck]=items;
    storeLoaded[ck]=true;
    if(storeCat!==ck)return;
    renderStore();
  }catch(err){
    if(gen!==storeGen||seq!==catSeq[ck])return;
    storeLoaded[ck]=false;
    if(storeCat!==ck)return;
    const srcTag=`当前源：<code>${esc(src.mode)}</code>${src.url?` · <code>${esc(src.url)}</code>`:""}`;
    net.className="banner warn";net.style.display="block";
    net.innerHTML=useForgejo
      ? `无法直连 Forgejo（${esc(err.message||"网络或 CORS 受限")}）。${srcTag}<br>请在 Forgejo <code>app.ini</code> 开启 <code>[cors] ENABLED = true</code> 与 <code>ALLOW_DOMAIN = *</code>，或改填已带 CORS 的 <code>registry.json</code> 地址。`
      : `无法访问商店源（${esc(err.message||"网络不通")}）。${srcTag}<br>若填写的是本地 Forgejo 根地址请将下方数据源切换为「Forgejo / Gitea 站点」；若当前连着离线热点 <b>MOCHI-AP</b>，请先到「Wi-Fi」连上家里网络再用局域网 IP 打开本页。`;
    box.innerHTML="";
  }
}

$("btn-refresh").onclick=()=>{storeLoaded[storeCat]=false;loadStore(storeCat);};
$("q").oninput=renderStore;
$("btn-repo").onclick=async()=>{
  const v=$("repo-in").value.trim();if(!v)return;
  const gen=storeGen;
  msg(`正在拉取 ${v}...`);
  try{
    const res=await fetchRepoItems(v,storeCat);
    if(gen!==storeGen)return;
    const ck=res.kind,c=STORE_CATS[ck];
    catSeq[ck]++;
    for(const it of res.items){
      const ix=storeCache[ck].findIndex(x=>x.id===it.id&&x.repo===it.repo);
      if(ix>=0)storeCache[ck][ix]=it;else storeCache[ck].unshift(it);
    }
    storeLoaded[ck]=true;
    if(storeCat!==ck){
      document.querySelectorAll('.segb[data-g="store"]').forEach(x=>x.classList.toggle("on",x.dataset.s===ck));
      setStoreCat(ck);
    }else{
      renderStore();
    }
    msg(`已加载 ${res.items.length} 个${c.label}，点击右侧「一键安装」即可写入手表`);
  }catch(e){
    if(gen!==storeGen)return;
    msg(`拉取失败：${e.message||e}`);
  }
};

function fmtRssi(rssi){
  if(typeof rssi!=="number")return {text:"纯热点 MOCHI-AP",cls:"",weak:false};
  if(rssi>=-60)return {text:`${rssi} dBm（信号优秀）`,cls:"color:#6cebb2",weak:false};
  if(rssi>=-72)return {text:`${rssi} dBm（信号良好）`,cls:"color:#52e8f2",weak:false};
  return {text:`${rssi} dBm（信号偏弱，建议靠近路由器再升级）`,cls:"color:#f2cc60;font-weight:600",weak:true};
}
async function loadWifiStatus(){
  try{
    const r=await apiFetch("/api/wifi");const w=await r.json();
    const box=$("wifi-st");
    if(w.sta_connected){
      const rf=fmtRssi(w.rssi);
      box.className="banner good";
      box.innerHTML=`已接入局域网 <b>${esc(w.saved_ssid)}</b> · <span style="${rf.cls}">${esc(rf.text)}</span><br>局域网地址：<a style="color:#52e8f2" href="http://${esc(w.sta_ip)}/">http://${esc(w.sta_ip)}/</a>（手机连同一 Wi-Fi 打开此地址即可逛社区与 OTA）`;
    }else if(w.sta_connecting){
      box.className="banner warn";
      box.textContent=`正在连接家里 Wi-Fi「${w.saved_ssid}」...（连接成功后手表屏幕会自动显示局域网 IP）`;
    }else if(w.saved_ssid){
      box.className="banner warn";
      box.textContent=`已保存「${w.saved_ssid}」但当前未连上，已自动保留加密热点 MOCHI-AP (192.168.4.1)`;
    }else{
      box.className="banner";
      box.textContent="当前仅开启加密热点 MOCHI-AP (192.168.4.1)，尚未保存家里 Wi-Fi";
    }
    if(w.saved_ssid&&!$("w-ssid").value)$("w-ssid").value=w.saved_ssid;
  }catch(e){}
}
$("btn-wscan").onclick=async()=>{
  if(otaBusy)return;
  const btn=$("btn-wscan"),box=$("wifi-scan-list");
  btn.disabled=true;btn.textContent="扫描中（约 2 秒）...";
  box.innerHTML='<div class="sub">正在扫描附近 2.4GHz Wi-Fi...</div>';
  try{
    const r=await apiFetch("/api/wifi/scan");
    if(!r.ok)throw new Error(await r.text()||`HTTP ${r.status}`);
    const d=await r.json();
    const list=Array.isArray(d.networks)?d.networks:[];
    if(!list.length){box.innerHTML='<div class="sub">未扫描到可用的 2.4GHz Wi-Fi，可手动输入或重试。</div>';return;}
    box.innerHTML="";
    for(const n of list){
      const rf=fmtRssi(n.rssi);
      const row=document.createElement("div");row.className="row";row.style.cursor="pointer";
      const left=document.createElement("div");
      left.innerHTML=`<b>${esc(n.ssid)}</b> <span class="meta">CH${Number(n.ch)||0} · ${n.open?"开放":"加密"}</span><div class="meta" style="${rf.cls}">${esc(rf.text)}</div>`;
      const pick=document.createElement("button");pick.textContent="选择";
      const selectNet=()=>{
        $("w-ssid").value=n.ssid;
        if(n.open){$("w-pass").value="";msg(`已选开放 Wi-Fi：${n.ssid}，点「保存并连接」即可`);}
        else{$("w-pass").focus();msg(`已选 2.4GHz Wi-Fi：${n.ssid}，请输入密码后点「保存并连接」`);}
      };
      row.onclick=selectNet;pick.onclick=e=>{e.stopPropagation();selectNet();};
      row.append(left,pick);box.appendChild(row);
    }
  }catch(err){
    box.innerHTML=`<div class="banner warn">扫描失败：${esc(err.message||err)}</div>`;
  }finally{
    btn.disabled=otaBusy;btn.textContent="扫描附近 2.4GHz Wi-Fi";
  }
};

$("btn-wsave").onclick=async()=>{
  const ssid=$("w-ssid").value,password=$("w-pass").value;
  if(!ssid.length){msg("请输入 Wi-Fi 名称");return;}
  try{
    const r=await apiFetch("/api/wifi",{method:"POST",headers:{"Content-Type":"application/json"},body:JSON.stringify({ssid,password})});
    const t=r.ok?"":await r.text();
    msg(r.ok?"已保存并开始连接家里 Wi-Fi，请留意手表屏幕出现的局域网 IP！":`保存 Wi-Fi 失败：${t}`);
    if(otaBusy)return;
    loadWifiStatus();
    if(wifiTimer)clearInterval(wifiTimer);
    if(r.ok&&!otaBusy){let n=0;wifiTimer=setInterval(()=>{if(otaBusy||!unlocked){clearInterval(wifiTimer);wifiTimer=null;return;}loadWifiStatus();if(++n>=8){clearInterval(wifiTimer);wifiTimer=null;}},1500);}
  }catch(e){msg(`保存 Wi-Fi 失败：${e.message||e}`);}
};
$("btn-wclr").onclick=async()=>{
  const yes=await showConfirmModal(
    "确认忘记家里 Wi-Fi？",
    "清除后手表将断开当前局域网，并切回纯热点 MOCHI-AP (192.168.4.1) 模式。",
    "确认清除 Wi-Fi",true
  );
  if(!yes)return;
  try{
    const r=await apiFetch("/api/wifi",{method:"DELETE"});
    $("w-ssid").value="";$("w-pass").value="";
    msg(r.ok?"已清除家里 Wi-Fi，恢复纯 MOCHI-AP 模式":"清除失败");
    loadWifiStatus();
  }catch(e){msg(`清除失败：${e.message||e}`);}
};
{
  const initSrc=getStoreSource();
  $("reg-mode").value=initSrc.mode;
  $("reg-url").value=initSrc.url;
  $("reg-url").disabled=(initSrc.mode==="github");
}
$("reg-mode").onchange=()=>{
  const m=$("reg-mode").value;
  $("reg-url").disabled=(m==="github");
  if(m==="forgejo")$("reg-url").placeholder="如 http://192.168.x.x:3333";
  else if(m==="registry")$("reg-url").placeholder="如 https://raw.githubusercontent.com/m0eak/ESP32-MochiBit/main/community/registry.json";
  else $("reg-url").placeholder="GitHub 公开模式无需填写地址";
};
$("btn-reg-save").onclick=()=>{
  const m=$("reg-mode").value;
  const u=m==="github"?"":$("reg-url").value.trim();
  if(m!=="github"&&!/^https?:\/\//i.test(u)){msg("请输入以 http:// 或 https:// 开头的完整地址");return;}
  lsSet(REG_MODE_KEY,m);
  lsSet(REG_KEY,u);
  storeGen++;
  storeCache={pet:[],food:[],game:[]};
  storeLoaded={pet:false,food:false,game:false};
  msg("已保存商店数据源，正在刷新...");
  loadStore(storeCat);
};

const DEFAULT_OTA_URL="https://m0eak.github.io/ESP32-MochiBit/ota/latest.json";
$("ota-url").value=lsGet(OTA_KEY)||DEFAULT_OTA_URL;
$("btn-ota-reset").onclick=()=>{if(otaBusy)return;lsSet(OTA_KEY,"");$("ota-url").value=DEFAULT_OTA_URL;msg("已恢复默认官方 OTA 更新源");};
$("btn-ota-mclose").onclick=()=>{$("ota-lock").classList.remove("on");};
function setOtaProgress(pct,text){
  const p=Math.max(0,Math.min(100,pct));
  $("ota-bar").style.width=p+"%";
  $("ota-mbar").style.width=p+"%";
  $("ota-st").textContent=text;
  $("ota-mst").textContent=text;
}
async function loadOtaInfo(){
  if(otaInfoInFlight)return;
  otaInfoInFlight=true;
  try{
    otaInfo=await fetchPublicInfo(3500);
    let rssiVal=null;
    try{
      const sr=await apiFetch("/api/auth/status");
      if(sr.ok){authStatus=await sr.json();rssiVal=authStatus.rssi;}
    }catch(e){}
    const maxKb=Math.floor((otaInfo.ota_max_bytes||0)/1024);
    const rf=fmtRssi(rssiVal);
    if(otaInfo.ota_busy&&!otaBusy){
      $("ota-info").className="banner warn";
      $("ota-info").innerHTML=`检测到手表仍在处理或清理上一次升级连接，请稍候数秒自动恢复...<br>板型：<b>${esc(otaInfo.board_id)}</b> · 当前版本：<b>v${esc(otaInfo.version)}</b>`;
      ["btn-ota-chk","btn-ota-local","ota-fi","btn-ota-go"].forEach(id=>{const el=$(id);if(el)el.disabled=true;});
      scheduleOtaPoll();
      return;
    }
    if(otaPollTimer){clearTimeout(otaPollTimer);otaPollTimer=null;}
    if(!otaBusy){
      ["btn-ota-chk","ota-fi","btn-ota-go"].forEach(id=>{const el=$(id);if(el)el.disabled=false;});
      if($("btn-ota-local"))$("btn-ota-local").disabled=!localOtaFile;
    }
    $("ota-info").className=rf.weak?"banner warn":"banner good";
    $("ota-info").innerHTML=`板型：<b>${esc(otaInfo.board_id)}</b> · 当前版本：<b>v${esc(otaInfo.version)}</b><br>运行槽位：<code>${esc(otaInfo.running_slot)}</code> → 写入目标：<code>${esc(otaInfo.next_slot)}</code>（上限 ${maxKb} KB）<br>无线信号：<span style="${rf.cls}">${esc(rf.text)}</span>`;
  }catch(e){
    $("ota-info").className="banner warn";$("ota-info").textContent="读取设备 OTA 信息失败";
  }finally{
    otaInfoInFlight=false;
  }
}
function scheduleOtaPoll(){
  if(otaPollTimer||otaBusy||!unlocked)return;
  otaPollTimer=setTimeout(async()=>{otaPollTimer=null;if(!otaBusy&&unlocked){await loadOtaInfo();if(!otaBusy&&unlocked&&otaInfo&&otaInfo.ota_busy)scheduleOtaPoll();}},2000);
}
function setOtaUiBusy(on,keepModal){
  otaBusy=on;
  if(on&&wifiTimer){clearInterval(wifiTimer);wifiTimer=null;}
  if(on&&otaPollTimer){clearTimeout(otaPollTimer);otaPollTimer=null;}
  ["btn-ota-chk","btn-ota-reset","btn-ota-local","ota-fi","btn-ota-go","btn-wscan","btn-save-exp","btn-save-imp","save-fi","food-fi","game-fi"].forEach(id=>{const el=$(id);if(el)el.disabled=on;});
  if(!on&&$("btn-ota-local"))$("btn-ota-local").disabled=!localOtaFile;
  if(!on&&$("btn-save-imp"))$("btn-save-imp").disabled=!localSaveFile||saveBusy;
  if(on){
    $("ota-mtitle").textContent="正在空中升级固件，请勿刷新或关闭页面";
    $("ota-mdone").style.display="none";
    $("ota-lock").classList.add("on");
  }else if(!keepModal){
    $("ota-lock").classList.remove("on");
  }
}
function uploadOtaBlob(blob,expectedSha,alreadyBusy){
  if(!alreadyBusy&&otaBusy)return;
  if(!authToken){if(alreadyBusy)setOtaUiBusy(false);showAuthLock("会话已失效，请重新输入 PIN");return;}
  if(!blob||blob.size<328){if(alreadyBusy)setOtaUiBusy(false);msg("固件体积过小，已取消");return;}
  if(otaInfo&&otaInfo.ota_max_bytes&&blob.size>otaInfo.ota_max_bytes){if(alreadyBusy)setOtaUiBusy(false);msg("固件超出目标 OTA 分区上限");return;}
  if(!alreadyBusy)setOtaUiBusy(true);
  const prevSlot=otaInfo?otaInfo.running_slot:"";
  const prevVer=otaInfo?otaInfo.version:"";
  let uploadDone=false,verifyTimer=null;
  const clearVerifyTimer=()=>{if(verifyTimer){clearTimeout(verifyTimer);verifyTimer=null;}};
  const armVerifyTimer=()=>{if(!verifyTimer)verifyTimer=setTimeout(()=>{verifyTimer=null;try{xhr.abort();}catch(e){}},25000);};
  $("ota-bar-wrap").style.display="block";
  setOtaProgress(0,`正在上传固件 (${(blob.size/1024).toFixed(1)} KB)，期间请勿刷新或断电...`);
  const url=expectedSha?`/api/ota?sha256=${encodeURIComponent(expectedSha)}`:"/api/ota";
  const xhr=new XMLHttpRequest();
  xhr.open("POST",url,true);
  xhr.timeout=190000;
  xhr.setRequestHeader("Content-Type","application/octet-stream");
  xhr.setRequestHeader("X-Mochi-Token",authToken);
  xhr.upload.onprogress=e=>{
    if(e.lengthComputable&&e.total>0){
      if(e.loaded>=e.total){uploadDone=true;armVerifyTimer();}
      const pct=Math.min(100,Math.round(e.loaded*100/e.total));
      setOtaProgress(pct,pct<100?`空中写入中 ${pct}% (${(e.loaded/1024).toFixed(0)}/${(e.total/1024).toFixed(0)} KB)...`:"写入完成，正在做 SHA-256 与镜像校验...");
    }
  };
  xhr.upload.onload=()=>{uploadDone=true;armVerifyTimer();};
  xhr.onload=()=>{
    clearVerifyTimer();
    if(xhr.status===401){
      setOtaUiBusy(false);
      showAuthLock("会话已过期，请重新输入屏幕 4 位 PIN 后重试升级");
      return;
    }
    if(xhr.status>=200&&xhr.status<300){
      setOtaProgress(100,"升级成功！手表正在重启切换到新槽位（约 3~5 秒），存档与宠物均已保留。");
      $("ota-mtitle").textContent="升级成功！手表正在重启";
      $("ota-mdone").style.display="flex";
      setOtaUiBusy(false,true);
      msg("Web OTA 升级成功，手表正在重启！");
    }else{
      setOtaUiBusy(false);
      $("ota-st").textContent=`升级被拒绝 (HTTP ${xhr.status})：${xhr.responseText||"未知错误"}`;
      msg(`OTA 失败：${xhr.responseText||xhr.status}`);
    }
  };
  const recoverAmbiguous=async()=>{
    clearVerifyTimer();
    if(uploadDone){
      const text="上传已达 100% 但连接断开，结果待确认，正在重连手表核对版本...";
      $("ota-st").textContent=text;msg(text);
      setOtaProgress(100,text);
      const deadline=Date.now()+35000;
      for(let i=0;i<15&&Date.now()<deadline;i++){
        if(i){
          const waitMs=Math.min(2000,Math.max(0,deadline-Date.now()));
          if(waitMs>0)await new Promise(resolve=>setTimeout(resolve,waitMs));
        }
        const remain=deadline-Date.now();
        if(remain<=0)break;
        try{
          const info=await fetchPublicInfo(Math.min(3000,remain));
          otaInfo=info;
          if((prevSlot&&info.running_slot!==prevSlot)||(prevVer&&info.version!==prevVer)){
            const ok=`已确认手表重启至新槽位：v${info.version} (${info.running_slot})。`;
            $("ota-mtitle").textContent="升级已确认生效";
            $("ota-mdone").style.display="flex";
            setOtaProgress(100,ok);msg(ok);setOtaUiBusy(false,true);return;
          }
          if(info.ota_busy===false){
            const old=prevSlot
              ?`手表仍运行原槽位 v${info.version} (${info.running_slot})，升级未生效，请检查信号后重试。`
              :`手表当前处于空闲状态 (v${info.version} / ${info.running_slot})，请确认版本后决定是否重试。`;
            $("ota-st").textContent=old;msg(old);setOtaUiBusy(false);loadOtaInfo();return;
          }
        }catch(e){}
      }
      const unk="35 秒内暂未连回手表（可能已重启并退出热点）。请查看手表屏幕确认是否重启完成。";
      $("ota-mtitle").textContent="请查看手表确认状态";
      $("ota-mdone").style.display="flex";
      setOtaProgress(100,unk);msg(unk);setOtaUiBusy(false,true);
      return;
    }
    setOtaUiBusy(false);
    $("ota-st").textContent="网络连接中断，升级已安全中止（旧版本未受影响）";
    msg("OTA 上传网络中断");
  };
  xhr.onerror=recoverAmbiguous;
  xhr.ontimeout=recoverAmbiguous;
  xhr.onabort=recoverAmbiguous;
  xhr.send(blob);
}
$("ota-fi").onchange=e=>{
  localOtaFile=e.target.files[0]||null;
  $("btn-ota-local").disabled=!localOtaFile||otaBusy;
  if(localOtaFile)msg(`已选择本地固件：${localOtaFile.name} (${(localOtaFile.size/1024).toFixed(1)} KB)`);
};
$("btn-ota-local").onclick=async()=>{
  if(otaBusy||!localOtaFile)return;
  const yes=await showConfirmModal(
    "确认开始本地空中升级？",
    `即将写入固件：${localOtaFile.name} (${(localOtaFile.size/1024).toFixed(1)} KB)\n\n写入过程请勿关闭手表电源或刷新页面；你的存档与已安装宠物将被完整保留。`,
    "开始空中升级",false
  );
  if(!yes)return;
  uploadOtaBlob(localOtaFile,"",false);
};
$("btn-ota-chk").onclick=async()=>{
  if(otaBusy)return;
  const u=$("ota-url").value.trim();
  if(!u){msg("请先填写 latest.json 地址");return;}
  lsSet(OTA_KEY,u);
  if(!otaInfo)await loadOtaInfo();
  const box=$("ota-remote");
  box.innerHTML='<div class="sub">正在拉取更新清单...</div>';
  try{
    const mf=await fetchDual([u],true,null,65536);
    if(!mf||typeof mf!=="object"||mf.schema_version!==1){box.innerHTML='<div class="banner warn">更新清单格式或 schema_version 不受支持</div>';return;}
    if(!otaInfo||!Number.isInteger(otaInfo.ota_max_bytes)||otaInfo.ota_max_bytes<328){box.innerHTML='<div class="banner warn">未获取到有效的手表 OTA 分区上限，请刷新页面重试</div>';return;}
    const entry=mf.boards&&typeof mf.boards==="object"?mf.boards[otaInfo.board_id]:null;
    if(!entry||typeof entry!=="object"){box.innerHTML='<div class="banner warn">清单中未找到适配本板型的固件条目</div>';return;}
    if(typeof entry.url!=="string"||!/^https?:\/\//i.test(entry.url)){box.innerHTML='<div class="banner warn">固件地址必须以 http:// 或 https:// 开头</div>';return;}
    if(!Number.isInteger(entry.chip_id)||!Number.isInteger(otaInfo.chip_id)||entry.chip_id!==otaInfo.chip_id){box.innerHTML='<div class="banner warn">清单固件芯片型号缺失或与手表不匹配</div>';return;}
    if(!Number.isInteger(entry.size)||entry.size<328||entry.size>otaInfo.ota_max_bytes){box.innerHTML='<div class="banner warn">清单固件体积无效或超过手表 OTA 分区上限</div>';return;}
    if(typeof entry.version!=="string"||entry.version.length<1||entry.version.length>31){box.innerHTML='<div class="banner warn">清单固件版本号无效</div>';return;}
    const sha=String(entry.sha256||"").trim();
    if(!/^[0-9a-f]{64}$/i.test(sha)){box.innerHTML='<div class="banner warn">清单缺少合法的 64 位 SHA-256 摘要，已拒绝在线升级</div>';return;}
    const same=entry.version===otaInfo.version;
    const headTxt=same
      ? `当前已是最新版本 <b>v${esc(entry.version)}</b>（暂无更新）`
      : `发现新版本 <b>v${esc(entry.version)}</b>`;
    const btnTxt=same ? "重新刷写此版本" : "下载并一键空中升级";
    box.innerHTML=`<div class="banner ${same?"":"good"}">${headTxt}<br>体积：${entry.size?(entry.size/1024).toFixed(1)+" KB":"--"} · SHA256：<code>${esc(sha.slice(0,12))}...</code><div class="meta" style="margin-top:4px;white-space:pre-line">${esc(entry.notes||"")}</div><div class="btns" style="margin-top:8px"><button class="pri" id="btn-ota-go">${btnTxt}</button></div></div>`;
    $("btn-ota-go").onclick=async()=>{
      if(otaBusy)return;
      const yes=await showConfirmModal(
        `确认升级到 v${entry.version}？`,
        `固件体积：${(entry.size/1024).toFixed(1)} KB\nSHA-256：${sha.slice(0,16)}...\n\n升级期间请勿断电或刷新页面；存档、Wi-Fi 与已安装插件均会保留。`,
        "确认下载并升级",false
      );
      if(!yes)return;
      setOtaUiBusy(true);
      $("ota-bar-wrap").style.display="block";
      setOtaProgress(0,"正在下载固件到浏览器内存...");
      const controller=new AbortController(),timeout=setTimeout(()=>controller.abort(),60000);
      try{
        const resp=await fetch(entry.url,{signal:controller.signal,credentials:"omit",cache:"no-store"});
        if(!resp.ok)throw new Error(`下载失败 HTTP ${resp.status}`);
        const maxBytes=Math.min(otaInfo.ota_max_bytes,entry.size);
        const clRaw=resp.headers.get("Content-Length");
        const hasValidCl=clRaw!==null&&/^\d+$/.test(clRaw.trim());
        // CDNs (e.g. GitHub Pages) may transparently gzip .bin responses, so wire Content-Length
        // can be smaller than decoded entry.size while cross-origin Fetch hides Content-Encoding.
        // Guard only invalid/oversized wire lengths here; decoded totalBytes is strictly checked below.
        if(clRaw!==null&&(!hasValidCl||Number(clRaw)<=0||Number(clRaw)>otaInfo.ota_max_bytes)){
          controller.abort();
          throw new Error("固件 Content-Length 非法或超过槽位上限");
        }
        const chunks=[];let totalBytes=0;
        if(resp.body&&resp.body.getReader){
          const reader=resp.body.getReader();
          while(true){
            const part=await reader.read();if(part.done)break;
            totalBytes+=part.value.byteLength;
            if(totalBytes>maxBytes){controller.abort();throw new Error("下载固件超过允许体积上限");}
            chunks.push(part.value);
            setOtaProgress(Math.min(100,Math.floor(totalBytes*100/entry.size)),`正在下载固件到浏览器内存... ${Math.floor(totalBytes*100/entry.size)}%`);
          }
        }else{
          if(!hasValidCl){
            controller.abort();
            throw new Error("当前浏览器不支持流式校验且源站未提供 Content-Length，请改用本地上传");
          }
          const data=new Uint8Array(await resp.arrayBuffer());totalBytes=data.byteLength;
          if(totalBytes>maxBytes)throw new Error("下载固件超过允许体积上限");
          chunks.push(data);setOtaProgress(100,"正在下载固件到浏览器内存... 100%");
        }
        if(totalBytes!==entry.size)throw new Error(`下载长度与清单不符（${totalBytes} / ${entry.size} 字节）`);
        const blob=new Blob(chunks,{type:"application/octet-stream"});
        uploadOtaBlob(blob,sha,true);
      }catch(err){
        setOtaUiBusy(false);
        $("ota-st").textContent=`下载失败：${err.message||err}`;
        msg(`固件下载失败：${err.message||err}`);
      }finally{clearTimeout(timeout);}
    };
  }catch(err){
    box.innerHTML=`<div class="banner warn">无法读取更新清单（${esc(err.message||err)}）。若当前连着纯离线热点 MOCHI-AP，请先在 Wi-Fi 页连上家里网络，或改用下方「方式 2」本地上传。</div>`;
  }
};

$("save-fi").onchange=e=>{
  localSaveFile=e.target.files[0]||null;
  $("btn-save-imp").disabled=!localSaveFile||saveBusy||otaBusy;
  if(localSaveFile)$("save-st").textContent=`已选择备份：${localSaveFile.name} (${localSaveFile.size} 字节)`;
};
$("btn-save-exp").onclick=async()=>{
  if(saveBusy||otaBusy)return;
  saveBusy=true;
  $("btn-save-exp").disabled=true;
  $("save-st").textContent="正在导出当前存档...";
  try{
    const r=await apiFetch("/api/save");
    if(!r.ok)throw new Error(await r.text()||`HTTP ${r.status}`);
    const blob=await r.blob();
    const d=new Date();
    const ds=`${d.getFullYear()}${String(d.getMonth()+1).padStart(2,"0")}${String(d.getDate()).padStart(2,"0")}`;
    const a=document.createElement("a");
    const u=URL.createObjectURL(blob);
    a.href=u;a.download=`mochibit_save_${ds}.msav`;
    document.body.appendChild(a);a.click();a.remove();
    setTimeout(()=>URL.revokeObjectURL(u),1000);
    $("save-st").textContent=`导出成功（${blob.size} 字节，不含 Wi-Fi 密码）`;
    msg("存档 .msav 已下载到设备");
  }catch(err){
    $("save-st").textContent=`导出失败：${err.message||err}`;
    msg(`导出存档失败：${err.message||err}`);
  }finally{
    saveBusy=false;
    $("btn-save-exp").disabled=otaBusy;
    $("btn-save-imp").disabled=!localSaveFile||otaBusy;
  }
};
$("btn-save-imp").onclick=async()=>{
  if(saveBusy||otaBusy||!localSaveFile)return;
  if(localSaveFile.size<16||localSaveFile.size>4112){msg("文件体积不符合 .msav 格式（16~4112 字节）");return;}
  const yes=await showConfirmModal(
    "确认导入并覆盖当前存档？",
    `备份文件：${localSaveFile.name} (${localSaveFile.size} 字节)\n\n将覆盖手表当前的宠物养成进度与主题/音量/亮度/时区设置。\n已安装的外置宠物包与家里 Wi-Fi 配置不会被删除。`,
    "确认恢复存档",true
  );
  if(!yes)return;
  saveBusy=true;
  $("btn-save-imp").disabled=true;
  $("btn-save-exp").disabled=true;
  $("save-st").textContent="正在校验并写入存档...";
  try{
    const buf=await localSaveFile.arrayBuffer();
    const r=await apiFetch("/api/save",{method:"POST",headers:{"Content-Type":"application/octet-stream"},body:buf});
    const txt=await r.text();
    if(!r.ok)throw new Error(txt||`HTTP ${r.status}`);
    let j={};try{j=JSON.parse(txt);}catch(e){}
    const stages=["蛋","幼年","少年","成年","天使"];
    const stName=stages[j.stage]||`阶段${j.stage}`;
    const wantSp=j.desired_species||j.species||"mochi";
    const fb=j.fallback_species?`（原宠物包 ${wantSp} 未安装，暂用内置 MOCHI 替身渲染，重装后将自动切回）`:"";
    $("save-st").textContent=`恢复成功！第 ${j.generation||1} 代 · ${stName} · 物种 ${wantSp}${fb}`;
    msg("存档已恢复并写入手表 NVS！");
    $("save-fi").value="";localSaveFile=null;
    loadPets();
  }catch(err){
    $("save-st").textContent=`恢复失败：${err.message||err}`;
    msg(`存档恢复失败：${err.message||err}`);
  }finally{
    saveBusy=false;
    $("btn-save-exp").disabled=otaBusy;
    $("btn-save-imp").disabled=!localSaveFile||otaBusy;
  }
};

bootPortal();
</script></body></html>)HTML";

bool is_strict_slug(const std::string& s) {
    if (s.empty() || s.size() > 15) return false;
    for (unsigned char c : s) {
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) {
            return false;
        }
    }
    return true;
}

std::string strip_query(const char* uri) {
    const char* q = std::strchr(uri, '?');
    return q ? std::string(uri, static_cast<size_t>(q - uri)) : std::string(uri);
}

std::string to_lower_copy(const std::string& s) {
    std::string out = s;
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

std::string to_upper_copy(const std::string& s) {
    std::string out = s;
    for (char& c : out) {
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    return out;
}

std::string url_decode_ascii_name(const std::string& raw) {
    std::string dec;
    dec.reserve(raw.size());
    for (size_t i = 0; i < raw.size() && dec.size() < 15; ++i) {
        char c = raw[i];
        if (c == '+') {
            c = ' ';
        } else if (c == '%' && i + 2 < raw.size()) {
            char hex[3] = {raw[i + 1], raw[i + 2], '\0'};
            char* endp = nullptr;
            const long v = std::strtol(hex, &endp, 16);
            if (endp == hex + 2) {
                c = static_cast<char>(v);
                i += 2;
            }
        }
        const unsigned char uc = static_cast<unsigned char>(c);
        if (uc >= 32 && uc <= 126 && c != '"' && c != '\\') {
            dec.push_back(c);
        }
    }
    return dec;
}

std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') {
            out.push_back('\\');
            out.push_back(static_cast<char>(c));
        } else if (c >= 32 && c != 127) {
            out.push_back(static_cast<char>(c));
        }
    }
    return out;
}

size_t json_escape_to_buf(char* dst, size_t cap, const char* src) {
    if (!dst || cap == 0) return 0;
    size_t pos = 0;
    if (src) {
        for (const unsigned char* p = reinterpret_cast<const unsigned char*>(src); *p && pos + 1 < cap; ++p) {
            if (*p == '"' || *p == '\\') {
                if (pos + 2 >= cap) break;
                dst[pos++] = '\\';
                dst[pos++] = static_cast<char>(*p);
            } else if (*p >= 32 && *p != 127) {
                dst[pos++] = static_cast<char>(*p);
            }
        }
    }
    dst[pos] = '\0';
    return pos;
}

bool parse_overwrite_query(httpd_req_t* req) {
    char qbuf[128]{};
    char ovbuf[16]{};
    if (httpd_req_get_url_query_str(req, qbuf, sizeof(qbuf)) == ESP_OK &&
        httpd_query_key_value(qbuf, "overwrite", ovbuf, sizeof(ovbuf)) == ESP_OK) {
        return (std::strcmp(ovbuf, "1") == 0 || std::strcmp(ovbuf, "true") == 0);
    }
    return false;
}

std::string strip_default_port_80(const std::string& authority) {
    if (authority.size() > 3 && authority.compare(authority.size() - 3, 3, ":80") == 0) {
        return authority.substr(0, authority.size() - 3);
    }
    return authority;
}

bool is_allowed_authority(const std::string& authority, const std::string& sta_ip) {
    if (authority.empty()) return false;
    const std::string host = strip_default_port_80(authority);
    if (host == AP_IP) return true;
    if (!sta_ip.empty() && host == sta_ip) return true;
    return false;
}

// Receive exact `len` bytes from HTTP request within `timeout_us` deadline; returns false on timeout/disconnect.
bool recv_exact_with_deadline(httpd_req_t* req, uint8_t* dst, size_t len, int64_t timeout_us) {
    const int64_t deadline = esp_timer_get_time() + timeout_us;
    size_t received = 0;
    while (received < len) {
        if (esp_timer_get_time() >= deadline) {
            return false;
        }
        const int r = httpd_req_recv(req, reinterpret_cast<char*>(dst + received), len - received);
        if (r == HTTPD_SOCK_ERR_TIMEOUT) {
            continue;
        }
        if (r <= 0) {
            return false;
        }
        received += static_cast<size_t>(r);
        if (esp_timer_get_time() > deadline) {
            return false;
        }
    }
    return true;
}

bool parse_json_int64(const std::string& json, const char* key, int64_t& out) {
    const std::string pattern = std::string("\"") + key + "\"";
    const size_t pos = json.find(pattern);
    if (pos == std::string::npos) return false;
    size_t colon = json.find(':', pos + pattern.size());
    if (colon == std::string::npos) return false;
    ++colon;
    while (colon < json.size() && (json[colon] == ' ' || json[colon] == '\t')) ++colon;
    if (colon >= json.size()) return false;
    char* endp = nullptr;
    const long long val = std::strtoll(json.c_str() + colon, &endp, 10);
    if (endp == json.c_str() + colon) return false;
    out = static_cast<int64_t>(val);
    return true;
}

// Parse flat JSON string field with basic escape unescaping (\" \\ \/)
bool parse_json_string(const std::string& json, const char* key, std::string& out) {
    const std::string pattern = std::string("\"") + key + "\"";
    const size_t pos = json.find(pattern);
    if (pos == std::string::npos) return false;
    size_t colon = json.find(':', pos + pattern.size());
    if (colon == std::string::npos) return false;
    ++colon;
    while (colon < json.size() && (json[colon] == ' ' || json[colon] == '\t')) ++colon;
    if (colon >= json.size() || json[colon] != '"') return false;
    ++colon;
    std::string res;
    while (colon < json.size()) {
        const char c = json[colon++];
        if (c == '"') {
            out = std::move(res);
            return true;
        }
        if (c == '\\' && colon < json.size()) {
            const char esc = json[colon++];
            if (esc == '"' || esc == '\\' || esc == '/') res.push_back(esc);
            else if (esc == 'n') res.push_back('\n');
            else if (esc == 't') res.push_back('\t');
            else res.push_back(esc);
        } else {
            res.push_back(c);
        }
    }
    return false;
}

esp_err_t send_close_error(httpd_req_t* req, const char* status, const char* content_type, const char* body) {
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, content_type);
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "Connection", "close");
    httpd_resp_send(req, body, HTTPD_RESP_USE_STRLEN);
    return ESP_FAIL;
}

} // namespace

WifiPortal::WifiPortal(
    TamagotchiApp& app,
    hal::Platform& platform,
    SemaphoreHandle_t app_mutex,
    OtaUpdater* ota
)
    : app_(app), platform_(platform), app_mutex_(app_mutex), ota_(ota) {
    wifi_op_mutex_ = xSemaphoreCreateMutex();
}

WifiPortal::~WifiPortal() {
    stop();
#ifdef CONFIG_PM_ENABLE
    if (pm_cpu_max_lock_) {
        esp_pm_lock_delete(pm_cpu_max_lock_);
        pm_cpu_max_lock_ = nullptr;
    }
    if (pm_no_sleep_lock_) {
        esp_pm_lock_delete(pm_no_sleep_lock_);
        pm_no_sleep_lock_ = nullptr;
    }
#endif
    if (wifi_op_mutex_) {
        vSemaphoreDelete(wifi_op_mutex_);
        wifi_op_mutex_ = nullptr;
    }
}

bool WifiPortal::set_enabled(bool on) {
    if (on) {
        return start();
    }
    stop();
    return !is_running() && server_ == nullptr;
}

uint32_t WifiPortal::current_session_gen() const {
    portENTER_CRITICAL(&state_mux_);
    const uint32_t gen = portal_session_gen_;
    portEXIT_CRITICAL(&state_mux_);
    return gen;
}

bool WifiPortal::is_session_gen_active(uint32_t gen) const {
    if (gen == 0) return false;
    portENTER_CRITICAL(&state_mux_);
    const bool ok = running_ && (portal_session_gen_ == gen) && (ota_pin_[0] != '\0');
    portEXIT_CRITICAL(&state_mux_);
    return ok;
}

hal::WifiPortalInfo WifiPortal::status_info() const {
    hal::WifiPortalInfo out{};
    portENTER_CRITICAL(&state_mux_);
    out.active = running_;
    out.sta_connected = sta_connected_;
    out.sta_connecting = sta_connecting_;
    if (sta_connected_ && sta_ip_[0] != '\0') {
        std::strncpy(out.ssid, saved_ssid_, sizeof(out.ssid) - 1);
        std::strncpy(out.ip, sta_ip_, sizeof(out.ip) - 1);
    } else if (sta_connecting_ && saved_ssid_[0] != '\0') {
        std::strncpy(out.ssid, saved_ssid_, sizeof(out.ssid) - 1);
        std::strncpy(out.ip, AP_IP, sizeof(out.ip) - 1);
    } else {
        std::strncpy(out.ssid, AP_SSID, sizeof(out.ssid) - 1);
        std::strncpy(out.ip, AP_IP, sizeof(out.ip) - 1);
    }
    std::memcpy(out.pin, ota_pin_, sizeof(out.pin));
    std::memcpy(out.ap_pass, ap_pass_, sizeof(out.ap_pass));
    portEXIT_CRITICAL(&state_mux_);
    out.ssid[sizeof(out.ssid) - 1] = '\0';
    out.ip[sizeof(out.ip) - 1] = '\0';
    out.ap_pass[sizeof(out.ap_pass) - 1] = '\0';
    return out;
}

bool WifiPortal::is_running() const {
    portENTER_CRITICAL(&state_mux_);
    const bool value = running_;
    portEXIT_CRITICAL(&state_mux_);
    return value;
}

void WifiPortal::revoke_session() {
    portENTER_CRITICAL(&state_mux_);
    ++portal_session_gen_;
    if (portal_session_gen_ == 0) ++portal_session_gen_;
    std::memset(session_tokens_, 0, sizeof(session_tokens_));
    token_write_idx_ = 0;
    std::memset(ota_pin_, 0, sizeof(ota_pin_));
    ota_pin_failures_ = 0;
    portEXIT_CRITICAL(&state_mux_);
}

bool WifiPortal::verify_host_and_origin(WifiPortal* self, httpd_req_t* req) {
    if (!self || !req) return false;
    char ip_buf[16]{};
    portENTER_CRITICAL(&self->state_mux_);
    if (self->sta_connected_ && self->sta_ip_[0] != '\0') {
        std::memcpy(ip_buf, self->sta_ip_, sizeof(ip_buf));
    }
    portEXIT_CRITICAL(&self->state_mux_);
    ip_buf[sizeof(ip_buf) - 1] = '\0';
    const std::string live_sta_ip(ip_buf);

    const size_t host_len = httpd_req_get_hdr_value_len(req, "Host");
    if (host_len == 0 || host_len >= 64) {
        send_close_error(req, "403 Forbidden", "text/plain; charset=utf-8", "Invalid Host header");
        return false;
    }
    char host_buf[65]{};
    if (httpd_req_get_hdr_value_str(req, "Host", host_buf, sizeof(host_buf)) != ESP_OK ||
        !is_allowed_authority(host_buf, live_sta_ip)) {
        send_close_error(req, "403 Forbidden", "text/plain; charset=utf-8", "Host mismatch");
        return false;
    }

    const size_t orig_len = httpd_req_get_hdr_value_len(req, "Origin");
    if (orig_len > 0) {
        if (orig_len >= 96) {
            send_close_error(req, "403 Forbidden", "text/plain; charset=utf-8", "Origin rejected");
            return false;
        }
        char orig_buf[97]{};
        if (httpd_req_get_hdr_value_str(req, "Origin", orig_buf, sizeof(orig_buf)) != ESP_OK) {
            send_close_error(req, "403 Forbidden", "text/plain; charset=utf-8", "Origin read failed");
            return false;
        }
        std::string orig(orig_buf);
        if (orig.size() <= 7 || to_lower_copy(orig.substr(0, 7)) != "http://") {
            send_close_error(req, "403 Forbidden", "text/plain; charset=utf-8", "Origin scheme rejected");
            return false;
        }
        const std::string auth = orig.substr(7);
        if (auth.find_first_of("/?#@") != std::string::npos ||
            !is_allowed_authority(auth, live_sta_ip) ||
            strip_default_port_80(auth) != strip_default_port_80(host_buf)) {
            send_close_error(req, "403 Forbidden", "text/plain; charset=utf-8", "Cross-origin request rejected");
            return false;
        }
    }
    return true;
}

bool WifiPortal::verify_session_token(WifiPortal* self, httpd_req_t* req, uint32_t* out_gen) {
    if (out_gen) *out_gen = 0;
    if (!verify_host_and_origin(self, req)) {
        return false;
    }
    const size_t tok_len = httpd_req_get_hdr_value_len(req, "X-Mochi-Token");
    char got[33]{};
    bool format_ok = (tok_len == 32 &&
                      httpd_req_get_hdr_value_str(req, "X-Mochi-Token", got, sizeof(got)) == ESP_OK);
    if (format_ok) {
        for (int i = 0; i < 32; ++i) {
            const char c = got[i];
            if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
                format_ok = false;
                break;
            }
        }
    }

    bool matched = false;
    uint32_t matched_gen = 0;
    if (format_ok) {
        portENTER_CRITICAL(&self->state_mux_);
        if (self->running_ && self->ota_pin_[0] != '\0') {
            for (size_t s = 0; s < MAX_SESSION_TOKENS; ++s) {
                if (self->session_tokens_[s][0] == '\0') continue;
                uint8_t diff = 0;
                for (int i = 0; i < 32; ++i) {
                    diff |= static_cast<uint8_t>(got[i] ^ self->session_tokens_[s][i]);
                }
                if (diff == 0) {
                    matched = true;
                    matched_gen = self->portal_session_gen_;
                }
            }
        }
        portEXIT_CRITICAL(&self->state_mux_);
    }

    if (!matched) {
        send_close_error(req, "401 Unauthorized", "application/json",
                         "{\"ok\":false,\"auth_required\":true,\"error\":\"Unauthorized; unlock with watch PIN\"}");
        return false;
    }
    if (out_gen) *out_gen = matched_gen;
    return true;
}

bool WifiPortal::reject_nonempty_body(httpd_req_t* req) {
    if (req && req->content_len != 0) {
        send_close_error(req, "400 Bad Request", "text/plain; charset=utf-8", "unexpected request body");
        return true;
    }
    return false;
}

bool WifiPortal::reject_if_ota_busy(WifiPortal* self, httpd_req_t* req, bool close_sock) {
    if (!self || !self->ota_ || !self->ota_->is_busy()) return false;
    if (close_sock) {
        send_close_error(req, "409 Conflict", "text/plain; charset=utf-8", "OTA update in progress");
    } else {
        httpd_resp_set_status(req, "409 Conflict");
        httpd_resp_set_type(req, "text/plain; charset=utf-8");
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        httpd_resp_send(req, "OTA update in progress", HTTPD_RESP_USE_STRLEN);
    }
    return true;
}

bool WifiPortal::load_wifi_creds(std::string& ssid, std::string& pass) const {
    ssid.clear();
    pass.clear();
    std::lock_guard<std::mutex> nvs_lk(nvs_io_mutex());
    nvs_handle_t h = 0;
    if (nvs_open(WIFI_NVS_NS, NVS_READONLY, &h) != ESP_OK) {
        return false;
    }
    // Prefer single-record atomic versioned blob ("creds_v1") so power loss can never mix old/new SSID+pass.
    uint8_t blob_buf[sizeof(WifiCredsBlobV1)]{};
    size_t blob_len = sizeof(blob_buf);
    const esp_err_t eb = nvs_get_blob(h, "creds_v1", blob_buf, &blob_len);
    if (eb == ESP_OK) {
        nvs_close(h);
        return decode_wifi_creds_v1(blob_buf, blob_len, ssid, pass);
    }
    if (eb != ESP_ERR_NVS_NOT_FOUND) {
        nvs_close(h);
        return false;
    }
    // Backward-compatible fallback for legacy devices flashed before creds_v1
    char sbuf[33]{};
    char pbuf[65]{};
    size_t slen = sizeof(sbuf);
    size_t plen = sizeof(pbuf);
    const esp_err_t es = nvs_get_str(h, "ssid", sbuf, &slen);
    if (nvs_get_str(h, "pass", pbuf, &plen) != ESP_OK) {
        pbuf[0] = '\0';
    }
    nvs_close(h);
    if (es != ESP_OK || sbuf[0] == '\0') {
        return false;
    }
    ssid = sbuf;
    pass = pbuf;
    return true;
}

bool WifiPortal::save_wifi_creds(const std::string& ssid, const std::string& pass) {
    WifiCredsBlobV1 blob{};
    if (!encode_wifi_creds_v1(ssid, pass, blob)) {
        return false;
    }
    {
        std::lock_guard<std::mutex> nvs_lk(nvs_io_mutex());
        if (is_ota_pending_verify()) {
            return false;
        }
        nvs_handle_t h = 0;
        if (nvs_open(WIFI_NVS_NS, NVS_READWRITE, &h) != ESP_OK) {
            return false;
        }
        // Single atomic NVS blob write: either the complete new (SSID+pass+CRC32) commits or old creds remain intact!
        const esp_err_t e1 = nvs_set_blob(h, "creds_v1", &blob, sizeof(blob));
        const esp_err_t e2 = (e1 == ESP_OK) ? nvs_commit(h) : e1;
        nvs_close(h);
        if (e1 != ESP_OK || e2 != ESP_OK) {
            return false;
        }
    }
    portENTER_CRITICAL(&state_mux_);
    std::memset(saved_ssid_, 0, sizeof(saved_ssid_));
    saved_ssid_len_ = std::min<size_t>(ssid.size(), 32);
    std::memcpy(saved_ssid_, ssid.data(), saved_ssid_len_);
    portEXIT_CRITICAL(&state_mux_);
    return true;
}

bool WifiPortal::clear_wifi_creds() {
    {
        std::lock_guard<std::mutex> nvs_lk(nvs_io_mutex());
        if (is_ota_pending_verify()) {
            return false;
        }
        nvs_handle_t h = 0;
        const esp_err_t open_err = nvs_open(WIFI_NVS_NS, NVS_READWRITE, &h);
        if (open_err != ESP_OK && open_err != ESP_ERR_NVS_NOT_FOUND) {
            return false;
        }
        if (open_err == ESP_OK) {
            const esp_err_t e1 = nvs_erase_all(h);
            const esp_err_t e2 = nvs_commit(h);
            nvs_close(h);
            if (e1 != ESP_OK || e2 != ESP_OK) {
                return false;
            }
        }
    }
    portENTER_CRITICAL(&state_mux_);
    saved_ssid_len_ = 0;
    saved_ssid_[0] = '\0';
    sta_ip_[0] = '\0';
    sta_desired_ = false;
    sta_connected_ = false;
    sta_connecting_ = false;
    sta_retries_ = 0;
    portEXIT_CRITICAL(&state_mux_);
    return true;
}

bool WifiPortal::apply_sta_config_and_connect(const std::string& ssid, const std::string& pass, uint32_t expected_gen) {
    if (!running_ || !wifi_op_mutex_ || ssid.empty() || ssid.size() > 32 || pass.size() > 64) {
        return false;
    }

    xSemaphoreTake(wifi_op_mutex_, portMAX_DELAY);

    portENTER_CRITICAL(&state_mux_);
    const bool gen_ok = running_ && (expected_gen == 0 || (portal_session_gen_ == expected_gen && ota_pin_[0] != '\0'));
    const bool was_active_sta = gen_ok && (sta_connected_ || sta_connecting_);
    if (gen_ok) {
        sta_desired_ = false;
        sta_reconnect_deferred_ = false;
        sta_connected_ = false;
        sta_connecting_ = false;
        sta_ip_[0] = '\0';
        sta_suppress_disconnect_ = was_active_sta;
    }
    portEXIT_CRITICAL(&state_mux_);

    if (!gen_ok) {
        xSemaphoreGive(wifi_op_mutex_);
        return false;
    }

    if (was_active_sta) {
        esp_wifi_disconnect();
    }

    wifi_mode_t cur_mode = WIFI_MODE_AP;
    if (esp_wifi_get_mode(&cur_mode) == ESP_OK && cur_mode != WIFI_MODE_APSTA) {
        if (esp_wifi_set_mode(WIFI_MODE_APSTA) != ESP_OK) {
            xSemaphoreGive(wifi_op_mutex_);
            return false;
        }
    }
    const esp_err_t proto_err = esp_wifi_set_protocol(WIFI_IF_STA, WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G);
    if (proto_err != ESP_OK) {
        ESP_LOGW(TAG, "esp_wifi_set_protocol(STA, 11b/g) failed: %s", esp_err_to_name(proto_err));
    }

    wifi_config_t sta_cfg{};
    std::memcpy(sta_cfg.sta.ssid, ssid.data(), std::min<size_t>(ssid.size(), sizeof(sta_cfg.sta.ssid)));
    std::memcpy(sta_cfg.sta.password, pass.data(), std::min<size_t>(pass.size(), sizeof(sta_cfg.sta.password)));
    sta_cfg.sta.threshold.authmode = pass.empty() ? WIFI_AUTH_OPEN : WIFI_AUTH_WPA_PSK;
    sta_cfg.sta.pmf_cfg.capable = true;
    sta_cfg.sta.pmf_cfg.required = false;

    if (esp_wifi_set_config(WIFI_IF_STA, &sta_cfg) != ESP_OK) {
        xSemaphoreGive(wifi_op_mutex_);
        return false;
    }

    portENTER_CRITICAL(&state_mux_);
    std::memset(saved_ssid_, 0, sizeof(saved_ssid_));
    saved_ssid_len_ = std::min<size_t>(ssid.size(), 32);
    std::memcpy(saved_ssid_, ssid.data(), saved_ssid_len_);
    sta_desired_ = true;
    sta_connected_ = false;
    sta_connecting_ = true;
    sta_retries_ = 0;
    sta_ip_[0] = '\0';
    portEXIT_CRITICAL(&state_mux_);

    const esp_err_t err = esp_wifi_connect();
    if (err != ESP_OK) {
        portENTER_CRITICAL(&state_mux_);
        sta_connecting_ = false;
        portEXIT_CRITICAL(&state_mux_);
        xSemaphoreGive(wifi_op_mutex_);
        return false;
    }

    xSemaphoreGive(wifi_op_mutex_);
    return true;
}

void WifiPortal::wifi_event_handler(void* arg, esp_event_base_t base, int32_t id, void* data) {
    auto* self = static_cast<WifiPortal*>(arg);
    if (!self || !self->wifi_op_mutex_) return;

    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        xSemaphoreTake(self->wifi_op_mutex_, portMAX_DELAY);
        bool should_connect = false;
        portENTER_CRITICAL(&self->state_mux_);
        should_connect = self->sta_desired_ && self->sta_connecting_ && self->saved_ssid_len_ > 0;
        portEXIT_CRITICAL(&self->state_mux_);
        if (should_connect) {
            const esp_err_t conn_err = esp_wifi_connect();
            if (conn_err != ESP_OK) {
                ESP_LOGW(TAG, "Initial STA connect failed (%s); clearing connecting state", esp_err_to_name(conn_err));
                portENTER_CRITICAL(&self->state_mux_);
                self->sta_connecting_ = false;
                portEXIT_CRITICAL(&self->state_mux_);
            }
        }
        xSemaphoreGive(self->wifi_op_mutex_);
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        xSemaphoreTake(self->wifi_op_mutex_, portMAX_DELAY);
        const bool ota_busy = (self->ota_ && self->ota_->is_busy());
        bool retry = false;
        bool suppressed = false;
        bool skipped_ota = false;
        int retry_num = 0;
        portENTER_CRITICAL(&self->state_mux_);
        if (self->sta_suppress_disconnect_) {
            self->sta_suppress_disconnect_ = false;
            suppressed = true;
        } else {
            self->sta_connected_ = false;
            self->sta_ip_[0] = '\0';
            if (ota_busy) {
                self->sta_connecting_ = false;
                if (self->sta_desired_) {
                    self->sta_reconnect_deferred_ = true;
                    skipped_ota = true;
                }
            } else if (self->sta_desired_ && self->sta_retries_ < MAX_STA_RETRIES) {
                ++self->sta_retries_;
                retry_num = self->sta_retries_;
                self->sta_connecting_ = true;
                retry = true;
            } else {
                self->sta_connecting_ = false;
            }
        }
        portEXIT_CRITICAL(&self->state_mux_);
        if (!suppressed) {
            if (skipped_ota) {
                ESP_LOGI(TAG, "Deferring STA reconnect until OTA transfer finishes");
            } else if (retry) {
                ESP_LOGI(TAG, "STA disconnected, retrying (%d/%d)...", retry_num, MAX_STA_RETRIES);
                const esp_err_t conn_err = esp_wifi_connect();
                if (conn_err != ESP_OK) {
                    ESP_LOGW(TAG, "STA reconnect failed (%s); clearing connecting state", esp_err_to_name(conn_err));
                    portENTER_CRITICAL(&self->state_mux_);
                    self->sta_connecting_ = false;
                    portEXIT_CRITICAL(&self->state_mux_);
                }
            } else {
                ESP_LOGW(TAG, "STA offline; keeping WPA2 SoftAP '%s' @ %s available", AP_SSID, AP_IP);
            }
        }
        xSemaphoreGive(self->wifi_op_mutex_);
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        auto* ev = static_cast<ip_event_got_ip_t*>(data);
        xSemaphoreTake(self->wifi_op_mutex_, portMAX_DELAY);
        wifi_ap_record_t ap_info{};
        esp_netif_ip_info_t cur_ip{};
        const bool got_ap = (esp_wifi_sta_get_ap_info(&ap_info) == ESP_OK);
        const bool got_live_ip = (ev && ev->esp_netif &&
                                  esp_netif_get_ip_info(ev->esp_netif, &cur_ip) == ESP_OK &&
                                  cur_ip.ip.addr != 0);
        char ip_buf[16]{};
        if (got_live_ip) {
            esp_ip4addr_ntoa(&cur_ip.ip, ip_buf, sizeof(ip_buf));
        }
        bool accepted = false;
        portENTER_CRITICAL(&self->state_mux_);
        if (self->running_ && self->sta_desired_ && self->saved_ssid_len_ > 0 && got_ap && got_live_ip) {
            const size_t ap_len = strnlen(reinterpret_cast<const char*>(ap_info.ssid), sizeof(ap_info.ssid));
            if (ap_len == self->saved_ssid_len_ &&
                std::memcmp(ap_info.ssid, self->saved_ssid_, self->saved_ssid_len_) == 0) {
                self->sta_connected_ = true;
                self->sta_connecting_ = false;
                self->sta_reconnect_deferred_ = false;
                self->sta_retries_ = 0;
                std::strncpy(self->sta_ip_, ip_buf, sizeof(self->sta_ip_) - 1);
                self->sta_ip_[sizeof(self->sta_ip_) - 1] = '\0';
                accepted = true;
            }
        }
        portEXIT_CRITICAL(&self->state_mux_);
        xSemaphoreGive(self->wifi_op_mutex_);
        if (accepted) {
            ESP_LOGI(TAG, "STA connected! Open http://%s/ on phone for management portal", ip_buf);
        }
    }
}

bool WifiPortal::start() {
    bool active_with_pin = false;
    portENTER_CRITICAL(&state_mux_);
    active_with_pin = running_ && (ota_pin_[0] != '\0');
    portEXIT_CRITICAL(&state_mux_);
    if (active_with_pin) return true;
    if (!wifi_op_mutex_) {
        ESP_LOGE(TAG, "wifi_op_mutex_ unavailable");
        return false;
    }
    if (is_running() || server_) {
        stop();
        if (is_running() || server_) {
            ESP_LOGE(TAG, "Previous portal instance still active; refusing duplicate start");
            return false;
        }
    }

    if (!netif_ready_) {
        esp_err_t err = esp_netif_init();
        if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
            ESP_LOGE(TAG, "esp_netif_init failed: %s", esp_err_to_name(err));
            return false;
        }
        err = esp_event_loop_create_default();
        if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
            ESP_LOGE(TAG, "esp_event_loop_create_default failed: %s", esp_err_to_name(err));
            return false;
        }
        if (!esp_netif_create_default_wifi_ap() || !esp_netif_create_default_wifi_sta()) {
            ESP_LOGE(TAG, "Failed to create default Wi-Fi AP/STA netifs");
            return false;
        }
        netif_ready_ = true;
    }

    auto release_pm_locks = [&]() {
#ifdef CONFIG_PM_ENABLE
        if (pm_cpu_max_held_) { esp_pm_lock_release(pm_cpu_max_lock_); pm_cpu_max_held_ = false; }
        if (pm_no_sleep_held_) { esp_pm_lock_release(pm_no_sleep_lock_); pm_no_sleep_held_ = false; }
#endif
    };
#ifdef CONFIG_PM_ENABLE
    if (!pm_no_sleep_lock_) {
        esp_pm_lock_create(ESP_PM_NO_LIGHT_SLEEP, 0, "mochi_portal_nosleep", &pm_no_sleep_lock_);
    }
    if (!pm_cpu_max_lock_) {
        esp_pm_lock_create(ESP_PM_CPU_FREQ_MAX, 0, "mochi_portal_cpumax", &pm_cpu_max_lock_);
    }
    if (pm_no_sleep_lock_ && !pm_no_sleep_held_ && esp_pm_lock_acquire(pm_no_sleep_lock_) == ESP_OK) pm_no_sleep_held_ = true;
    if (pm_cpu_max_lock_ && !pm_cpu_max_held_ && esp_pm_lock_acquire(pm_cpu_max_lock_) == ESP_OK) pm_cpu_max_held_ = true;
#endif

    wifi_init_config_t init_cfg = WIFI_INIT_CONFIG_DEFAULT();
    init_cfg.nvs_enable = 0;
    esp_err_t err = esp_wifi_init(&init_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_init failed: %s", esp_err_to_name(err));
        release_pm_locks();
        return false;
    }

    if (esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, this, &wifi_ev_inst_) != ESP_OK ||
        esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, this, &ip_ev_inst_) != ESP_OK) {
        ESP_LOGE(TAG, "Failed to register Wi-Fi event handlers");
        if (wifi_ev_inst_) { esp_event_handler_instance_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_ev_inst_); wifi_ev_inst_ = nullptr; }
        if (ip_ev_inst_) { esp_event_handler_instance_unregister(IP_EVENT, IP_EVENT_STA_GOT_IP, ip_ev_inst_); ip_ev_inst_ = nullptr; }
        esp_wifi_deinit();
        release_pm_locks();
        return false;
    }

    std::string home_ssid, home_pass;
    const bool has_home = load_wifi_creds(home_ssid, home_pass);

    // Clear prior tokens & bump session generation BEFORE starting RF.
    portENTER_CRITICAL(&state_mux_);
    ++portal_session_gen_;
    ota_pin_[0] = '\0';
    ap_pass_[0] = '\0';
    ota_pin_failures_ = 0;
    std::memset(session_tokens_, 0, sizeof(session_tokens_));
    token_write_idx_ = 0;
    std::memset(saved_ssid_, 0, sizeof(saved_ssid_));
    saved_ssid_len_ = 0;
    sta_desired_ = false;
    sta_suppress_disconnect_ = false;
    sta_reconnect_deferred_ = false;
    sta_connected_ = false;
    sta_connecting_ = false;
    sta_retries_ = 0;
    sta_ip_[0] = '\0';
    portEXIT_CRITICAL(&state_mux_);

    // Harvest true hardware RF RNG entropy in silent STA mode (zero SoftAP beacons, zero I2S/ADC conflict!)
    // so the per-session 4-digit PIN and WPA2-PSK SoftAP password "MOCHI<PIN>" are configured BEFORE AP starts.
    uint32_t pin_rand = 0;
    bool rf_ok = (esp_wifi_set_mode(WIFI_MODE_STA) == ESP_OK) && (esp_wifi_start() == ESP_OK);
    if (rf_ok) {
        pin_rand = esp_random();
        esp_wifi_stop();
    } else {
        ESP_LOGE(TAG, "Failed to prime RF hardware RNG for SoftAP password");
        esp_event_handler_instance_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_ev_inst_);
        esp_event_handler_instance_unregister(IP_EVENT, IP_EVENT_STA_GOT_IP, ip_ev_inst_);
        wifi_ev_inst_ = nullptr;
        ip_ev_inst_ = nullptr;
        esp_wifi_deinit();
        release_pm_locks();
        return false;
    }

    char pin_buf[5]{};
    char pass_buf[16]{};
    const unsigned pin_val = static_cast<unsigned>(pin_rand % 10000u);
    std::snprintf(pin_buf, sizeof(pin_buf), "%04u", pin_val);
    std::snprintf(pass_buf, sizeof(pass_buf), "MOCHI%04u", pin_val);

    portENTER_CRITICAL(&state_mux_);
    std::memcpy(ota_pin_, pin_buf, sizeof(ota_pin_));
    std::memcpy(ap_pass_, pass_buf, sizeof(ap_pass_));
    ota_pin_failures_ = 0;
    if (has_home) {
        saved_ssid_len_ = std::min<size_t>(home_ssid.size(), 32);
        std::memcpy(saved_ssid_, home_ssid.data(), saved_ssid_len_);
    }
    sta_desired_ = has_home;
    sta_connecting_ = has_home;
    portEXIT_CRITICAL(&state_mux_);

    wifi_config_t ap_cfg{};
    std::strncpy(reinterpret_cast<char*>(ap_cfg.ap.ssid), AP_SSID, sizeof(ap_cfg.ap.ssid) - 1);
    ap_cfg.ap.ssid_len = static_cast<uint8_t>(std::strlen(AP_SSID));
    std::strncpy(reinterpret_cast<char*>(ap_cfg.ap.password), pass_buf, sizeof(ap_cfg.ap.password) - 1);
    ap_cfg.ap.channel = 1;
    ap_cfg.ap.max_connection = 2;
    ap_cfg.ap.authmode = WIFI_AUTH_WPA2_PSK;
    ap_cfg.ap.pmf_cfg.capable = true;
    ap_cfg.ap.pmf_cfg.required = false;

    bool use_sta = has_home;
    bool wifi_ok = (esp_wifi_set_mode(use_sta ? WIFI_MODE_APSTA : WIFI_MODE_AP) == ESP_OK) &&
                   (esp_wifi_set_config(WIFI_IF_AP, &ap_cfg) == ESP_OK);

    if (wifi_ok && use_sta) {
        wifi_config_t sta_cfg{};
        std::memcpy(sta_cfg.sta.ssid, home_ssid.data(), std::min<size_t>(home_ssid.size(), sizeof(sta_cfg.sta.ssid)));
        std::memcpy(sta_cfg.sta.password, home_pass.data(), std::min<size_t>(home_pass.size(), sizeof(sta_cfg.sta.password)));
        sta_cfg.sta.threshold.authmode = home_pass.empty() ? WIFI_AUTH_OPEN : WIFI_AUTH_WPA_PSK;
        sta_cfg.sta.pmf_cfg.capable = true;
        sta_cfg.sta.pmf_cfg.required = false;
        const esp_err_t sta_cfg_err = esp_wifi_set_config(WIFI_IF_STA, &sta_cfg);
        if (sta_cfg_err != ESP_OK) {
            // Degrade cleanly to pure WPA2 SoftAP if saved STA creds are rejected so user can always reconfigure!
            ESP_LOGW(TAG, "Saved STA config rejected (%s); degrading to pure WPA2 SoftAP", esp_err_to_name(sta_cfg_err));
            use_sta = false;
            portENTER_CRITICAL(&state_mux_);
            sta_desired_ = false;
            sta_connecting_ = false;
            portEXIT_CRITICAL(&state_mux_);
            wifi_ok = (esp_wifi_set_mode(WIFI_MODE_AP) == ESP_OK) &&
                      (esp_wifi_set_config(WIFI_IF_AP, &ap_cfg) == ESP_OK);
        }
    }

    if (wifi_ok) {
        // Lock 802.11b/g (inherently 20 MHz, no 802.11n 64-QAM/A-MPDU RX sensitivity cliff on compact antennas).
        err = esp_wifi_set_protocol(WIFI_IF_AP, WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G);
        if (err != ESP_OK) ESP_LOGW(TAG, "esp_wifi_set_protocol(AP, 11b/g) failed: %s", esp_err_to_name(err));
        if (use_sta) {
            err = esp_wifi_set_protocol(WIFI_IF_STA, WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G);
            if (err != ESP_OK) ESP_LOGW(TAG, "esp_wifi_set_protocol(STA, 11b/g) failed: %s", esp_err_to_name(err));
        }
    }

    xSemaphoreTake(wifi_op_mutex_, portMAX_DELAY);
    const esp_err_t start_err = wifi_ok ? esp_wifi_start() : ESP_FAIL;
    if (start_err == ESP_OK) {
        err = esp_wifi_set_ps(WIFI_PS_NONE);
        if (err != ESP_OK) ESP_LOGW(TAG, "esp_wifi_set_ps(WIFI_PS_NONE) failed: %s", esp_err_to_name(err));
        err = esp_wifi_set_max_tx_power(60);
        if (err != ESP_OK) ESP_LOGW(TAG, "esp_wifi_set_max_tx_power(60) failed: %s", esp_err_to_name(err));
    }
    xSemaphoreGive(wifi_op_mutex_);

    if (!wifi_ok || start_err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to start Wi-Fi portal");
        portENTER_CRITICAL(&state_mux_);
        ota_pin_[0] = '\0';
        ap_pass_[0] = '\0';
        ota_pin_failures_ = 0;
        std::memset(session_tokens_, 0, sizeof(session_tokens_));
        portEXIT_CRITICAL(&state_mux_);
        esp_event_handler_instance_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_ev_inst_);
        esp_event_handler_instance_unregister(IP_EVENT, IP_EVENT_STA_GOT_IP, ip_ev_inst_);
        wifi_ev_inst_ = nullptr;
        ip_ev_inst_ = nullptr;
        esp_wifi_deinit();
        release_pm_locks();
        return false;
    }

    httpd_config_t http_cfg = HTTPD_DEFAULT_CONFIG();
    http_cfg.uri_match_fn = httpd_uri_match_wildcard;
    http_cfg.stack_size = 10240;
    http_cfg.max_uri_handlers = MAX_PORTAL_URI_HANDLERS;
    http_cfg.lru_purge_enable = true;
    http_cfg.recv_wait_timeout = 3;
    http_cfg.send_wait_timeout = 15;
    if (httpd_start(&server_, &http_cfg) != ESP_OK) {
        ESP_LOGE(TAG, "httpd_start failed");
        portENTER_CRITICAL(&state_mux_);
        ota_pin_[0] = '\0';
        ap_pass_[0] = '\0';
        ota_pin_failures_ = 0;
        std::memset(session_tokens_, 0, sizeof(session_tokens_));
        portEXIT_CRITICAL(&state_mux_);
        esp_wifi_stop();
        esp_event_handler_instance_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_ev_inst_);
        esp_event_handler_instance_unregister(IP_EVENT, IP_EVENT_STA_GOT_IP, ip_ev_inst_);
        wifi_ev_inst_ = nullptr;
        ip_ev_inst_ = nullptr;
        esp_wifi_deinit();
        release_pm_locks();
        return false;
    }

    const httpd_uri_t routes[] = {
        {"/",                   HTTP_GET,    handle_index,               this},
        {"/api/info",           HTTP_GET,    handle_get_info,            this},
        {"/api/auth/unlock",    HTTP_POST,   handle_post_auth_unlock,    this},
        {"/api/auth/status",    HTTP_GET,    handle_get_auth_status,     this},
        {"/api/storage/format", HTTP_POST,   handle_post_storage_format, this},
        {"/api/pets",           HTTP_GET,    handle_get_pets,            this},
        {"/api/pets/*",         HTTP_PUT,    handle_put_pet,             this},
        {"/api/pets/*",         HTTP_POST,   handle_post_pet,            this},
        {"/api/pets/*",         HTTP_DELETE, handle_delete_pet,          this},
        {"/api/foods",          HTTP_GET,    handle_get_foods,           this},
        {"/api/foods/*",        HTTP_PUT,    handle_put_food,            this},
        {"/api/foods/*",        HTTP_DELETE, handle_delete_food,         this},
        {"/api/games",          HTTP_GET,    handle_get_games,           this},
        {"/api/games/*",        HTTP_PUT,    handle_put_game,            this},
        {"/api/games/*",        HTTP_DELETE, handle_delete_game,         this},
        {"/api/time",           HTTP_POST,   handle_post_time,           this},
        {"/api/wifi/scan",      HTTP_GET,    handle_scan_wifi,           this},
        {"/api/wifi",           HTTP_GET,    handle_get_wifi,            this},
        {"/api/wifi",           HTTP_POST,   handle_post_wifi,           this},
        {"/api/wifi",           HTTP_DELETE, handle_delete_wifi,         this},
        {"/api/save",           HTTP_GET,    handle_get_save,            this},
        {"/api/save",           HTTP_POST,   handle_post_save,           this},
        {"/api/ota",            HTTP_POST,   handle_post_ota,            this},
    };
    static_assert(sizeof(routes) / sizeof(routes[0]) <= MAX_PORTAL_URI_HANDLERS,
                  "Increase MAX_PORTAL_URI_HANDLERS to fit all portal routes");

    for (const auto& r : routes) {
        err = httpd_register_uri_handler(server_, &r);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "httpd_register_uri_handler(%s) failed: %s", r.uri, esp_err_to_name(err));
            portENTER_CRITICAL(&state_mux_);
            ota_pin_[0] = '\0';
            ap_pass_[0] = '\0';
            ota_pin_failures_ = 0;
            std::memset(session_tokens_, 0, sizeof(session_tokens_));
            portEXIT_CRITICAL(&state_mux_);
            const esp_err_t stop_err = httpd_stop(server_);
            if (stop_err == ESP_OK) {
                server_ = nullptr;
                esp_wifi_stop();
                esp_event_handler_instance_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_ev_inst_);
                esp_event_handler_instance_unregister(IP_EVENT, IP_EVENT_STA_GOT_IP, ip_ev_inst_);
                wifi_ev_inst_ = nullptr;
                ip_ev_inst_ = nullptr;
                esp_wifi_deinit();
                release_pm_locks();
            } else {
                ESP_LOGE(TAG, "httpd_stop failed during route unwind (%s); preserving handle for cleanup retry",
                         esp_err_to_name(stop_err));
            }
            return false;
        }
    }

    portENTER_CRITICAL(&state_mux_);
    running_ = true;
    portEXIT_CRITICAL(&state_mux_);
    ESP_LOGI(TAG, "Wi-Fi portal started (mode=%s, WPA2 SoftAP='%s' @ http://%s/)",
             has_home ? "APSTA" : "AP", AP_SSID, AP_IP);
    return true;
}

void WifiPortal::stop() {
    if (!is_running() && !server_) return;
    // Immediately revoke all active session tokens and bump session generation BEFORE stopping httpd
    // so any in-flight request fails authentication / session-gen validation cleanly.
    portENTER_CRITICAL(&state_mux_);
    ++portal_session_gen_;
    std::memset(session_tokens_, 0, sizeof(session_tokens_));
    token_write_idx_ = 0;
    ota_pin_[0] = '\0';
    ap_pass_[0] = '\0';
    ota_pin_failures_ = 0;
    portEXIT_CRITICAL(&state_mux_);

    if (server_) {
        const esp_err_t err = httpd_stop(server_);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "httpd_stop failed (%s); preserving server handle and Wi-Fi for retry",
                     esp_err_to_name(err));
            return;
        }
        server_ = nullptr;
    }

    portENTER_CRITICAL(&state_mux_);
    sta_desired_ = false;
    sta_suppress_disconnect_ = true;
    sta_reconnect_deferred_ = false;
    sta_connecting_ = false;
    sta_connected_ = false;
    sta_ip_[0] = '\0';
    portEXIT_CRITICAL(&state_mux_);

    if (wifi_ev_inst_) {
        esp_event_handler_instance_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_ev_inst_);
        wifi_ev_inst_ = nullptr;
    }
    if (ip_ev_inst_) {
        esp_event_handler_instance_unregister(IP_EVENT, IP_EVENT_STA_GOT_IP, ip_ev_inst_);
        ip_ev_inst_ = nullptr;
    }
    esp_wifi_disconnect();
    esp_wifi_stop();
    esp_wifi_deinit();
#ifdef CONFIG_PM_ENABLE
    if (pm_cpu_max_held_) { esp_pm_lock_release(pm_cpu_max_lock_); pm_cpu_max_held_ = false; }
    if (pm_no_sleep_held_) { esp_pm_lock_release(pm_no_sleep_lock_); pm_no_sleep_held_ = false; }
#endif
    portENTER_CRITICAL(&state_mux_);
    running_ = false;
    portEXIT_CRITICAL(&state_mux_);
    ESP_LOGI(TAG, "Wi-Fi portal stopped (all tokens revoked, standby power restored)");
}

esp_err_t WifiPortal::handle_index(httpd_req_t* req) {
    if (reject_nonempty_body(req)) return ESP_FAIL;
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, kPortalHtml, HTTPD_RESP_USE_STRLEN);
}

// Public non-sensitive device info (preserves OTA reconnect polling contract without leaking RSSI/heap/Wi-Fi).
esp_err_t WifiPortal::handle_get_info(httpd_req_t* req) {
    if (reject_nonempty_body(req)) return ESP_FAIL;
    auto* self = static_cast<WifiPortal*>(req->user_ctx);
    if (!self->ota_) {
        httpd_resp_send_err(req, HTTPD_501_METHOD_NOT_IMPLEMENTED, "OTA not enabled");
        return ESP_OK;
    }
    const OtaDeviceInfo info = self->ota_->device_info();
    bool pin_locked = false;
    portENTER_CRITICAL(&self->state_mux_);
    pin_locked = (self->ota_pin_failures_ >= 5);
    portEXIT_CRITICAL(&self->state_mux_);

    const hal::StorageHealth st_health = self->platform_.pet_store_health();
    const bool storage_ok = self->platform_.has_pet_store();
    const bool storage_needs_format = (st_health == hal::StorageHealth::CorruptNeedsFormat);

    char buf[384];
    const int n = std::snprintf(
        buf, sizeof(buf),
        "{\"board_id\":\"%s\",\"version\":\"%s\",\"running_slot\":\"%s\","
        "\"next_slot\":\"%s\",\"ota_max_bytes\":%u,\"chip_id\":%u,\"ota_busy\":%s,"
        "\"auth_required\":true,\"pin_locked\":%s,\"storage_ok\":%s,\"storage_needs_format\":%s}",
        info.board_id.c_str(),
        info.version.c_str(),
        info.running_slot.c_str(),
        info.next_slot.c_str(),
        static_cast<unsigned>(info.ota_max_bytes),
        static_cast<unsigned>(info.chip_id),
        self->ota_->is_busy() ? "true" : "false",
        pin_locked ? "true" : "false",
        storage_ok ? "true" : "false",
        storage_needs_format ? "true" : "false"
    );
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, buf, n > 0 ? n : 0);
}

esp_err_t WifiPortal::handle_post_auth_unlock(httpd_req_t* req) {
    auto* self = static_cast<WifiPortal*>(req->user_ctx);
    if (!verify_host_and_origin(self, req)) {
        return ESP_FAIL;
    }
    if (req->content_len <= 0 || req->content_len > 128) {
        return send_close_error(req, "400 Bad Request", "application/json",
                                "{\"ok\":false,\"error\":\"Invalid unlock payload\"}");
    }
    char buf[129]{};
    const size_t body_len = static_cast<size_t>(req->content_len);
    if (!recv_exact_with_deadline(req, reinterpret_cast<uint8_t*>(buf), body_len, 3000000LL)) {
        return send_close_error(req, "408 Request Timeout", "application/json",
                                "{\"ok\":false,\"error\":\"Read timeout\"}");
    }
    const std::string body(buf, body_len);
    std::string pin;
    if (!parse_json_string(body, "pin", pin) || pin.size() != 4) {
        return send_close_error(req, "400 Bad Request", "application/json",
                                "{\"ok\":false,\"error\":\"请输入 4 位数字 PIN\"}");
    }

    char expected_pin[5]{};
    uint8_t fails = 0;
    bool active = false;
    uint32_t unlock_gen = 0;
    portENTER_CRITICAL(&self->state_mux_);
    active = self->running_;
    unlock_gen = self->portal_session_gen_;
    std::memcpy(expected_pin, self->ota_pin_, sizeof(expected_pin));
    fails = self->ota_pin_failures_;
    portEXIT_CRITICAL(&self->state_mux_);

    if (!active || expected_pin[0] == '\0') {
        return send_close_error(req, "403 Forbidden", "application/json",
                                "{\"ok\":false,\"error\":\"门户未就绪，请重试\"}");
    }
    if (fails >= 5) {
        return send_close_error(req, "429 Too Many Requests", "application/json",
                                "{\"ok\":false,\"locked\":true,\"error\":\"错误次数过多已锁定，请在手表退出并重开 Wi-Fi 门户刷新 PIN\"}");
    }

    uint8_t diff = 0;
    for (int i = 0; i < 4; ++i) {
        if (pin[i] < '0' || pin[i] > '9') diff |= 1u;
        diff |= static_cast<uint8_t>(pin[i] ^ expected_pin[i]);
    }
    if (diff != 0) {
        uint8_t new_fails = 0;
        bool still_same_gen = false;
        portENTER_CRITICAL(&self->state_mux_);
        still_same_gen = self->running_ && (self->portal_session_gen_ == unlock_gen) && (self->ota_pin_[0] != '\0');
        if (still_same_gen && self->ota_pin_failures_ < 5) ++self->ota_pin_failures_;
        new_fails = self->ota_pin_failures_;
        portEXIT_CRITICAL(&self->state_mux_);
        if (!still_same_gen) {
            return send_close_error(req, "403 Forbidden", "application/json",
                                    "{\"ok\":false,\"error\":\"门户会话已变更，请重试\"}");
        }
        if (new_fails >= 5) {
            return send_close_error(req, "429 Too Many Requests", "application/json",
                                    "{\"ok\":false,\"locked\":true,\"error\":\"连续输错 5 次已锁定，请在手表退出并重开 Wi-Fi 门户刷新 PIN\"}");
        }
        char err_json[160];
        std::snprintf(err_json, sizeof(err_json),
                      "{\"ok\":false,\"remaining\":%u,\"error\":\"PIN 不正确，剩余 %u 次机会\"}",
                      static_cast<unsigned>(5u - new_fails), static_cast<unsigned>(5u - new_fails));
        return send_close_error(req, "403 Forbidden", "application/json", err_json);
    }

    // Generate cryptographically random 128-bit session token (32 lowercase hex chars).
    uint8_t raw_tok[16]{};
    esp_fill_random(raw_tok, sizeof(raw_tok));
    static constexpr char kHex[] = "0123456789abcdef";
    char tok_hex[33]{};
    for (int i = 0; i < 16; ++i) {
        tok_hex[i * 2] = kHex[(raw_tok[i] >> 4) & 0x0Fu];
        tok_hex[i * 2 + 1] = kHex[raw_tok[i] & 0x0Fu];
    }

    bool committed_tok = false;
    portENTER_CRITICAL(&self->state_mux_);
    if (self->running_ && self->portal_session_gen_ == unlock_gen &&
        self->ota_pin_[0] != '\0' && self->ota_pin_failures_ < 5) {
        self->ota_pin_failures_ = 0;
        std::memcpy(self->session_tokens_[self->token_write_idx_], tok_hex, 33);
        self->token_write_idx_ = (self->token_write_idx_ + 1u) % MAX_SESSION_TOKENS;
        committed_tok = true;
    }
    portEXIT_CRITICAL(&self->state_mux_);
    if (!committed_tok) {
        return send_close_error(req, "403 Forbidden", "application/json",
                                "{\"ok\":false,\"error\":\"门户会话已变更或锁定，请重试\"}");
    }

    char ok_json[96];
    std::snprintf(ok_json, sizeof(ok_json), "{\"ok\":true,\"token\":\"%s\"}", tok_hex);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, ok_json);
}

esp_err_t WifiPortal::handle_get_auth_status(httpd_req_t* req) {
    if (reject_nonempty_body(req)) return ESP_FAIL;
    auto* self = static_cast<WifiPortal*>(req->user_ctx);
    if (!verify_session_token(self, req)) {
        return ESP_FAIL;
    }
    bool sta_conn = false;
    portENTER_CRITICAL(&self->state_mux_);
    sta_conn = self->sta_connected_;
    portEXIT_CRITICAL(&self->state_mux_);

    wifi_ap_record_t ap{};
    const bool has_rssi = sta_conn && (esp_wifi_sta_get_ap_info(&ap) == ESP_OK);
    char rssi_buf[16];
    if (has_rssi) {
        std::snprintf(rssi_buf, sizeof(rssi_buf), "%d", static_cast<int>(ap.rssi));
    } else {
        std::strncpy(rssi_buf, "null", sizeof(rssi_buf));
    }

    const hal::StorageHealth st_health = self->platform_.pet_store_health();
    const bool storage_ok = self->platform_.has_pet_store();
    const bool storage_needs_format = (st_health == hal::StorageHealth::CorruptNeedsFormat);
    const unsigned free_int = static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL));

    char buf[256];
    std::snprintf(
        buf, sizeof(buf),
        "{\"ok\":true,\"authenticated\":true,\"rssi\":%s,\"storage_ok\":%s,"
        "\"storage_needs_format\":%s,\"ota_busy\":%s,\"pending_verify\":%s,\"free_internal_heap\":%u}",
        rssi_buf,
        storage_ok ? "true" : "false",
        storage_needs_format ? "true" : "false",
        (self->ota_ && self->ota_->is_busy()) ? "true" : "false",
        is_ota_pending_verify() ? "true" : "false",
        free_int
    );
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, buf);
}

esp_err_t WifiPortal::handle_post_storage_format(httpd_req_t* req) {
    if (reject_nonempty_body(req)) return ESP_FAIL;
    auto* self = static_cast<WifiPortal*>(req->user_ctx);
    uint32_t start_gen = 0;
    if (!verify_session_token(self, req, &start_gen)) {
        return ESP_FAIL;
    }
    if (reject_if_ota_busy(self, req, true)) return ESP_FAIL;
    if (is_ota_pending_verify()) {
        return send_close_error(req, "409 Conflict", "text/plain; charset=utf-8",
                                "Firmware verification pending; storage format blocked");
    }

    bool stale = false;
    bool ok = false;
    if (self->app_mutex_) xSemaphoreTakeRecursive(self->app_mutex_, portMAX_DELAY);
    if (!self->is_session_gen_active(start_gen) || !self->app_.wifi_portal_on() ||
        (self->ota_ && self->ota_->is_busy()) || is_ota_pending_verify()) {
        stale = true;
    } else {
        ok = self->platform_.pet_store_format();
        if (ok) {
            self->app_.on_pet_store_formatted();
        }
    }
    if (self->app_mutex_) xSemaphoreGiveRecursive(self->app_mutex_);

    if (stale) {
        return send_close_error(req, "409 Conflict", "text/plain; charset=utf-8", "Portal session changed or OTA busy");
    }
    if (!ok) {
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "LittleFS format failed");
        return ESP_OK;
    }
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, "{\"ok\":true,\"storage_ok\":true}");
}

esp_err_t WifiPortal::handle_get_pets(httpd_req_t* req) {
    if (reject_nonempty_body(req)) return ESP_FAIL;
    auto* self = static_cast<WifiPortal*>(req->user_ctx);
    if (!verify_session_token(self, req)) {
        return ESP_FAIL;
    }
    std::string json;
    json.reserve(1280);

    size_t total_b = 0, used_b = 0;
    self->platform_.pet_store_usage(total_b, used_b);
    const hal::StorageHealth st_health = self->platform_.pet_store_health();
    const bool storage_ok = self->platform_.has_pet_store();
    const bool storage_needs_format = (st_health == hal::StorageHealth::CorruptNeedsFormat);

    if (self->app_mutex_) xSemaphoreTakeRecursive(self->app_mutex_, portMAX_DELAY);
    const auto& reg = self->app_.pets();
    const std::string active_id = reg.active().id;
    const std::string desired_id = self->app_.desired_species_id();
    const bool missing_species = self->app_.is_species_missing();

    json += "{\"active\":\"" + json_escape(active_id) + "\"";
    json += ",\"desired_id\":\"" + json_escape(desired_id) + "\"";
    char num_buf[192];
    std::snprintf(
        num_buf, sizeof(num_buf),
        ",\"missing_species\":%s,\"storage_ok\":%s,\"storage_needs_format\":%s,"
        "\"used_bytes\":%u,\"total_bytes\":%u,\"pets\":[",
        missing_species ? "true" : "false",
        storage_ok ? "true" : "false",
        storage_needs_format ? "true" : "false",
        static_cast<unsigned>(used_b),
        static_cast<unsigned>(total_b)
    );
    json += num_buf;
    const auto& all = reg.entries();
    for (size_t i = 0; i < all.size(); ++i) {
        if (i > 0) json += ',';
        char crc_hex[10]{};
        if (!all[i].built_in) {
            std::snprintf(crc_hex, sizeof(crc_hex), "%08x", static_cast<unsigned>(all[i].crc32));
        }
        char item[224];
        std::snprintf(
            item, sizeof(item),
            "{\"id\":\"%s\",\"name\":\"%s\",\"built_in\":%s,\"frames\":%u,\"width\":%u,\"height\":%u,\"crc32\":\"%s\"}",
            json_escape(all[i].id).c_str(),
            json_escape(all[i].name).c_str(),
            all[i].built_in ? "true" : "false",
            static_cast<unsigned>(all[i].frame_count),
            static_cast<unsigned>(all[i].width),
            static_cast<unsigned>(all[i].height),
            crc_hex
        );
        json += item;
    }
    json += "]}";
    if (self->app_mutex_) xSemaphoreGiveRecursive(self->app_mutex_);

    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, json.c_str(), static_cast<ssize_t>(json.size()));
}

esp_err_t WifiPortal::handle_put_pet(httpd_req_t* req) {
    auto* self = static_cast<WifiPortal*>(req->user_ctx);
    uint32_t start_gen = 0;
    if (!verify_session_token(self, req, &start_gen)) {
        return ESP_FAIL;
    }
    if (reject_if_ota_busy(self, req, true)) return ESP_FAIL;
    if (is_ota_pending_verify()) {
        return send_close_error(req, "409 Conflict", "text/plain; charset=utf-8",
                                "Firmware verification pending; pet upload blocked");
    }
    if (!self->platform_.has_pet_store()) {
        return send_close_error(req, "500 Internal Server Error", "text/plain; charset=utf-8",
                                "LittleFS /pets not mounted");
    }
    const std::string path = strip_query(req->uri);
    constexpr const char* PREFIX = "/api/pets/";
    if (path.rfind(PREFIX, 0) != 0) {
        return send_close_error(req, "400 Bad Request", "text/plain; charset=utf-8", "bad path");
    }
    const std::string id = to_lower_copy(path.substr(std::strlen(PREFIX)));
    if (!is_strict_slug(id)) {
        return send_close_error(req, "400 Bad Request", "text/plain; charset=utf-8",
                                "invalid pet id (use 1..15 [a-z0-9_-])");
    }
    if (req->content_len <= 0 || static_cast<size_t>(req->content_len) > MAX_TSPR_UPLOAD_BYTES) {
        return send_close_error(req, "400 Bad Request", "text/plain; charset=utf-8",
                                "file size must be 1..36940 bytes");
    }

    const size_t total_len = static_cast<size_t>(req->content_len);
    size_t total_b = 0, used_b = 0;
    if (self->platform_.pet_store_usage(total_b, used_b) && total_b > 0) {
        const size_t free_b = (total_b > used_b) ? (total_b - used_b) : 0;
        const size_t needed_b = ((total_len + LFS_BLOCK_SIZE - 1u) & ~(LFS_BLOCK_SIZE - 1u)) + LFS_SAFETY_HEADROOM_BYTES;
        if (free_b < needed_b) {
            return send_close_error(req, "507 Insufficient Storage", "text/plain; charset=utf-8",
                                    "LittleFS storage low; delete unused plugins first");
        }
    }

    // Optional ?name=<DISPLAY> and ?overwrite=1 from portal/community store
    std::string display_name = to_upper_copy(id);
    bool allow_overwrite = false;
    char qbuf[128]{};
    char nbuf[48]{};
    char ovbuf[16]{};
    if (httpd_req_get_url_query_str(req, qbuf, sizeof(qbuf)) == ESP_OK) {
        if (httpd_query_key_value(qbuf, "name", nbuf, sizeof(nbuf)) == ESP_OK) {
            const std::string decoded = url_decode_ascii_name(nbuf);
            if (!decoded.empty()) {
                display_name = decoded;
            }
        }
        if (httpd_query_key_value(qbuf, "overwrite", ovbuf, sizeof(ovbuf)) == ESP_OK) {
            allow_overwrite = (std::strcmp(ovbuf, "1") == 0 || std::strcmp(ovbuf, "true") == 0);
        }
    }

    const std::string eff_id = (id == "mochi") ? std::string("mochi_ext") : id;
    const std::string eff_name = (id == "mochi") ? std::string("MOCHI2") : display_name;

    // Check overwrite confirmation & 32-external-pet cap BEFORE touching LittleFS
    {
        bool cap_exceeded = false;
        bool exists_unconfirmed = false;
        if (self->app_mutex_) xSemaphoreTakeRecursive(self->app_mutex_, portMAX_DELAY);
        bool replacing = false;
        for (const auto& e : self->app_.pets().entries()) {
            if (e.id == eff_id) {
                replacing = true;
                break;
            }
        }
        if (replacing && !allow_overwrite) {
            exists_unconfirmed = true;
        } else if (!replacing && self->app_.pets().count() >= 33) {
            cap_exceeded = true;
        }
        if (self->app_mutex_) xSemaphoreGiveRecursive(self->app_mutex_);
        if (exists_unconfirmed) {
            char conflict_json[128];
            std::snprintf(conflict_json, sizeof(conflict_json),
                          "{\"ok\":false,\"exists\":true,\"id\":\"%s\",\"error\":\"pet already exists; confirm overwrite\"}",
                          json_escape(eff_id).c_str());
            return send_close_error(req, "409 Conflict", "application/json", conflict_json);
        }
        if (cap_exceeded) {
            return send_close_error(req, "400 Bad Request", "text/plain; charset=utf-8",
                                    "pet catalog full (max 32 external pets)");
        }
    }

    // Stream 2 KiB chunks simultaneously through TsprStreamValidator and LittleFS `.tmp`
    assets::TsprStreamValidator validator{};
    validator.reset(total_len);
    if (validator.failed()) {
        return send_close_error(req, "400 Bad Request", "text/plain; charset=utf-8", "invalid TSPR size");
    }

    constexpr size_t CHUNK_BYTES = 2048;
    std::unique_ptr<uint8_t[], games::MallocByteDeleter> chunk(static_cast<uint8_t*>(std::malloc(CHUNK_BYTES)));
    if (!chunk) {
        return send_close_error(req, "503 Service Unavailable", "text/plain; charset=utf-8", "out of memory for upload");
    }

    if (!self->platform_.pet_store_stream_open(eff_id.c_str())) {
        return send_close_error(req, "500 Internal Server Error", "text/plain; charset=utf-8",
                                "failed to open pet storage stream");
    }

    size_t received = 0;
    const int64_t deadline = esp_timer_get_time() + 8000000LL;
    while (received < total_len) {
        if (esp_timer_get_time() > deadline) {
            self->platform_.pet_store_stream_abort(eff_id.c_str());
            return send_close_error(req, "408 Request Timeout", "text/plain; charset=utf-8", "upload timeout");
        }
        const size_t want = std::min(CHUNK_BYTES, total_len - received);
        const int r = httpd_req_recv(req, reinterpret_cast<char*>(chunk.get()), want);
        if (r == HTTPD_SOCK_ERR_TIMEOUT) {
            continue;
        }
        if (r <= 0) {
            self->platform_.pet_store_stream_abort(eff_id.c_str());
            return send_close_error(req, "408 Request Timeout", "text/plain; charset=utf-8", "upload interrupted");
        }
        const size_t got = static_cast<size_t>(r);
        if (!validator.feed(chunk.get(), got)) {
            self->platform_.pet_store_stream_abort(eff_id.c_str());
            return send_close_error(req, "400 Bad Request", "text/plain; charset=utf-8",
                                    "invalid TSPR pack (header, palette index, or blank frame)");
        }
        if (!self->platform_.pet_store_stream_write(chunk.get(), got)) {
            self->platform_.pet_store_stream_abort(eff_id.c_str());
            return send_close_error(req, "507 Insufficient Storage", "text/plain; charset=utf-8",
                                    "pet storage full or write error");
        }
        received += got;
        if (esp_timer_get_time() > deadline) {
            self->platform_.pet_store_stream_abort(eff_id.c_str());
            return send_close_error(req, "408 Request Timeout", "text/plain; charset=utf-8", "upload timeout");
        }
    }

    assets::PetEntry meta{};
    if (!validator.finish(eff_id, eff_name, meta)) {
        self->platform_.pet_store_stream_abort(eff_id.c_str());
        return send_close_error(req, "400 Bad Request", "text/plain; charset=utf-8", "incomplete or invalid TSPR pack");
    }

    // Acquire app_mutex_ BEFORE rename() commit to serialize against rendering/readers, verify session generation,
    // and enforce overwrite confirmation atomically at commit time!
    bool stale_or_busy = false;
    bool exists_unconfirmed_at_commit = false;
    bool cap_exceeded_at_commit = false;
    bool commit_ok = false;
    bool reg_ok = false;
    bool auto_restored = false;
    std::string active_id;
    std::string desired_id;
    if (self->app_mutex_) xSemaphoreTakeRecursive(self->app_mutex_, portMAX_DELAY);
    if (!self->is_session_gen_active(start_gen) ||
        !self->app_.wifi_portal_on() ||
        (self->ota_ && self->ota_->is_busy()) ||
        is_ota_pending_verify() ||
        !self->platform_.has_pet_store()) {
        stale_or_busy = true;
        self->platform_.pet_store_stream_abort(eff_id.c_str());
    } else {
        bool replacing = false;
        for (const auto& e : self->app_.pets().entries()) {
            if (e.id == eff_id) {
                replacing = true;
                break;
            }
        }
        if (replacing && !allow_overwrite) {
            exists_unconfirmed_at_commit = true;
            self->platform_.pet_store_stream_abort(eff_id.c_str());
        } else if (!replacing && self->app_.pets().count() >= 33) {
            cap_exceeded_at_commit = true;
            self->platform_.pet_store_stream_abort(eff_id.c_str());
        } else {
            // Prepare catalog entry & verify reserved storage BEFORE rename() so post-commit publish
            // performs ZERO heap allocations on -fno-exceptions 0-PSRAM boards!
            assets::PetEntry prepared_entry{};
            bool prep_ok = self->app_.prepare_persisted_pet_entry(meta, prepared_entry);

            // If overwriting the currently active pet or auto-restoring the missing desired species,
            // pre-decode the candidate PetPack from `.tmp` BEFORE rename() so any read/decode failure
            // aborts cleanly while preserving the old `.tspr`, active pet, and catalog intact!
            const bool need_preload = (eff_id == self->app_.pets().active().id) ||
                                      (self->app_.is_species_missing() && eff_id == self->app_.desired_species_id());
            assets::PetPack staged_pack{};
            bool preload_ok = prep_ok;
            if (prep_ok && need_preload) {
                struct StagedReadCtx {
                    hal::Platform* plat;
                    const char* id;
                };
                StagedReadCtx sctx{&self->platform_, eff_id.c_str()};
                auto read_fn = [](void* raw_ctx, assets::PetRegistry::StreamChunkVisitor vis, void* vis_ctx) -> bool {
                    auto* sc = static_cast<StagedReadCtx*>(raw_ctx);
                    return sc->plat->pet_store_stream_read_staged(sc->id, vis, vis_ctx);
                };
                preload_ok = assets::PetRegistry::decode_tspr_from_stream(
                    prepared_entry.id, prepared_entry.name, +read_fn, &sctx, staged_pack
                );
                if (preload_ok) {
                    staged_pack.id = prepared_entry.id;
                    staged_pack.name = prepared_entry.name;
                    staged_pack.built_in = false;
                }
            }
            if (!preload_ok) {
                self->platform_.pet_store_stream_abort(eff_id.c_str());
                commit_ok = false;
            } else {
                // Also enforce atomic on-disk existence check inside LittleFS io_mutex_ right before rename()
                // so an unindexed .tspr already on LittleFS can never be silently overwritten without overwrite=1!
                bool disk_exists = false;
                commit_ok = self->platform_.pet_store_stream_commit(eff_id.c_str(), allow_overwrite, &disk_exists);
                if (disk_exists) {
                    exists_unconfirmed_at_commit = true;
                } else if (commit_ok) {
                    reg_ok = self->app_.register_persisted_pet(
                        std::move(prepared_entry), &auto_restored, need_preload ? &staged_pack : nullptr
                    );
                }
            }
            active_id = self->app_.pets().active().id;
            desired_id = self->app_.desired_species_id();
        }
    }
    if (self->app_mutex_) xSemaphoreGiveRecursive(self->app_mutex_);

    if (stale_or_busy) {
        return send_close_error(req, "409 Conflict", "text/plain; charset=utf-8",
                                "Portal session changed or OTA busy; upload aborted");
    }
    if (exists_unconfirmed_at_commit) {
        char conflict_json[128];
        std::snprintf(conflict_json, sizeof(conflict_json),
                      "{\"ok\":false,\"exists\":true,\"id\":\"%s\",\"error\":\"pet already exists; confirm overwrite\"}",
                      json_escape(eff_id).c_str());
        return send_close_error(req, "409 Conflict", "application/json", conflict_json);
    }
    if (cap_exceeded_at_commit) {
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "pet catalog full (max 32 external pets)");
        return ESP_OK;
    }
    if (!commit_ok) {
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "failed to commit pet file");
        return ESP_OK;
    }
    if (!reg_ok) {
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "failed to register pet pack");
        return ESP_OK;
    }

    char resp[192];
    std::snprintf(
        resp, sizeof(resp),
        "{\"ok\":true,\"id\":\"%s\",\"auto_restored\":%s,\"active\":\"%s\",\"desired_id\":\"%s\"}",
        json_escape(eff_id).c_str(),
        auto_restored ? "true" : "false",
        json_escape(active_id).c_str(),
        json_escape(desired_id).c_str()
    );
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, resp);
}

esp_err_t WifiPortal::handle_post_pet(httpd_req_t* req) {
    if (reject_nonempty_body(req)) return ESP_FAIL;
    auto* self = static_cast<WifiPortal*>(req->user_ctx);
    uint32_t start_gen = 0;
    if (!verify_session_token(self, req, &start_gen)) {
        return ESP_FAIL;
    }
    if (reject_if_ota_busy(self, req, true)) return ESP_FAIL;
    if (is_ota_pending_verify()) {
        return send_close_error(req, "409 Conflict", "text/plain; charset=utf-8",
                                "Firmware verification pending; pet select blocked");
    }
    const std::string path = strip_query(req->uri);
    constexpr const char* PREFIX = "/api/pets/";
    constexpr const char* SUFFIX = "/select";
    if (path.rfind(PREFIX, 0) != 0 || path.size() <= std::strlen(PREFIX) + std::strlen(SUFFIX) ||
        path.compare(path.size() - std::strlen(SUFFIX), std::strlen(SUFFIX), SUFFIX) != 0) {
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "unknown endpoint");
        return ESP_OK;
    }
    const std::string id = to_lower_copy(
        path.substr(std::strlen(PREFIX), path.size() - std::strlen(PREFIX) - std::strlen(SUFFIX))
    );
    if (!is_strict_slug(id)) {
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid pet id");
        return ESP_OK;
    }

    bool stale = false;
    bool ok = false;
    bool saved = false;
    std::string active_id, desired_id;
    if (self->app_mutex_) xSemaphoreTakeRecursive(self->app_mutex_, portMAX_DELAY);
    if (!self->is_session_gen_active(start_gen) || !self->app_.wifi_portal_on() ||
        (self->ota_ && self->ota_->is_busy()) || is_ota_pending_verify()) {
        stale = true;
    } else {
        ok = self->app_.select_pet(id);
        if (ok) saved = self->app_.save_now();
        active_id = self->app_.pets().active().id;
        desired_id = self->app_.desired_species_id();
    }
    if (self->app_mutex_) xSemaphoreGiveRecursive(self->app_mutex_);

    if (stale) {
        return send_close_error(req, "409 Conflict", "text/plain; charset=utf-8", "Portal session changed or OTA busy");
    }
    if (!ok) {
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "pet not found");
        return ESP_OK;
    }
    if (!saved) {
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "pet selected in RAM but NVS save failed");
        return ESP_OK;
    }
    char resp[128];
    std::snprintf(resp, sizeof(resp), "{\"ok\":true,\"active\":\"%s\",\"desired_id\":\"%s\"}",
                  json_escape(active_id).c_str(), json_escape(desired_id).c_str());
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, resp);
}

esp_err_t WifiPortal::handle_delete_pet(httpd_req_t* req) {
    if (reject_nonempty_body(req)) return ESP_FAIL;
    auto* self = static_cast<WifiPortal*>(req->user_ctx);
    uint32_t start_gen = 0;
    if (!verify_session_token(self, req, &start_gen)) {
        return ESP_FAIL;
    }
    if (reject_if_ota_busy(self, req, false)) return ESP_OK;
    if (is_ota_pending_verify()) {
        return send_close_error(req, "409 Conflict", "text/plain; charset=utf-8",
                                "Firmware verification pending; pet delete blocked");
    }
    if (!self->platform_.has_pet_store()) {
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "LittleFS /pets not mounted");
        return ESP_OK;
    }
    const std::string path = strip_query(req->uri);
    constexpr const char* PREFIX = "/api/pets/";
    if (path.rfind(PREFIX, 0) != 0) {
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad path");
        return ESP_OK;
    }
    const std::string id = to_lower_copy(path.substr(std::strlen(PREFIX)));
    if (id == "mochi") {
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "built-in mochi cannot be deleted");
        return ESP_OK;
    }
    if (!is_strict_slug(id)) {
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid pet id");
        return ESP_OK;
    }

    bool stale = false;
    bool ok = false;
    std::string active_id, desired_id;
    if (self->app_mutex_) xSemaphoreTakeRecursive(self->app_mutex_, portMAX_DELAY);
    if (!self->is_session_gen_active(start_gen) || !self->app_.wifi_portal_on() ||
        (self->ota_ && self->ota_->is_busy()) || is_ota_pending_verify()) {
        stale = true;
    } else {
        ok = self->app_.remove_pet(id);
        active_id = self->app_.pets().active().id;
        desired_id = self->app_.desired_species_id();
    }
    if (self->app_mutex_) xSemaphoreGiveRecursive(self->app_mutex_);

    if (stale) {
        return send_close_error(req, "409 Conflict", "text/plain; charset=utf-8", "Portal session changed or OTA busy");
    }

    if (!ok) {
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "pet not found or delete failed");
        return ESP_OK;
    }
    char resp[128];
    std::snprintf(resp, sizeof(resp), "{\"ok\":true,\"active\":\"%s\",\"desired_id\":\"%s\"}",
                  json_escape(active_id).c_str(), json_escape(desired_id).c_str());
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, resp);
}

esp_err_t WifiPortal::handle_get_foods(httpd_req_t* req) {
    if (reject_nonempty_body(req)) return ESP_FAIL;
    auto* self = static_cast<WifiPortal*>(req->user_ctx);
    if (!verify_session_token(self, req)) {
        return ESP_FAIL;
    }
    std::string json;
    json.reserve(1024);

    size_t total_b = 0, used_b = 0;
    self->platform_.pet_store_usage(total_b, used_b);
    const bool storage_ok = self->platform_.has_pet_store();

    if (self->app_mutex_) xSemaphoreTakeRecursive(self->app_mutex_, portMAX_DELAY);
    const auto& all = self->app_.foods().entries();
    char hdr_buf[128];
    std::snprintf(
        hdr_buf, sizeof(hdr_buf),
        "{\"storage_ok\":%s,\"used_bytes\":%u,\"total_bytes\":%u,\"foods\":[",
        storage_ok ? "true" : "false",
        static_cast<unsigned>(used_b),
        static_cast<unsigned>(total_b)
    );
    json += hdr_buf;
    for (size_t i = 0; i < all.size(); ++i) {
        if (i > 0) json += ',';
        char crc_hex[10]{};
        if (!all[i].built_in) {
            std::snprintf(crc_hex, sizeof(crc_hex), "%08x", static_cast<unsigned>(all[i].crc32));
        }
        char item[288];
        std::snprintf(
            item, sizeof(item),
            "{\"id\":\"%s\",\"label\":\"%s\",\"category\":\"%s\","
            "\"hunger_gain\":%u,\"happy_gain\":%u,\"energy_gain\":%u,"
            "\"width\":%u,\"height\":%u,\"frames\":%u,\"built_in\":%s,\"crc32\":\"%s\"}",
            json_escape(all[i].id).c_str(),
            json_escape(all[i].label).c_str(),
            all[i].category == FoodCategory::Snack ? "snack" : "meal",
            static_cast<unsigned>(all[i].hunger_gain),
            static_cast<unsigned>(all[i].happy_gain),
            static_cast<unsigned>(all[i].energy_gain),
            static_cast<unsigned>(all[i].width),
            static_cast<unsigned>(all[i].height),
            static_cast<unsigned>(all[i].frame_count),
            all[i].built_in ? "true" : "false",
            crc_hex
        );
        json += item;
    }
    json += "]}";
    if (self->app_mutex_) xSemaphoreGiveRecursive(self->app_mutex_);

    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, json.c_str(), static_cast<ssize_t>(json.size()));
}

esp_err_t WifiPortal::handle_put_food(httpd_req_t* req) {
    auto* self = static_cast<WifiPortal*>(req->user_ctx);
    uint32_t start_gen = 0;
    if (!verify_session_token(self, req, &start_gen)) {
        return ESP_FAIL;
    }
    if (reject_if_ota_busy(self, req, true)) return ESP_FAIL;
    if (is_ota_pending_verify()) {
        return send_close_error(req, "409 Conflict", "text/plain; charset=utf-8",
                                "Firmware verification pending; food upload blocked");
    }
    if (!self->platform_.has_pet_store()) {
        return send_close_error(req, "500 Internal Server Error", "text/plain; charset=utf-8",
                                "LittleFS /pets not mounted");
    }
    const std::string path = strip_query(req->uri);
    constexpr const char* PREFIX = "/api/foods/";
    if (path.rfind(PREFIX, 0) != 0) {
        return send_close_error(req, "400 Bad Request", "text/plain; charset=utf-8", "bad path");
    }
    const std::string id = to_lower_copy(path.substr(std::strlen(PREFIX)));
    if (!assets::is_strict_food_id(id)) {
        return send_close_error(req, "400 Bad Request", "text/plain; charset=utf-8",
                                "invalid food id (use 1..15 [a-z0-9_-])");
    }
    if (assets::is_reserved_food_id(id)) {
        return send_close_error(req, "403 Forbidden", "text/plain; charset=utf-8",
                                "built-in food id cannot be overwritten");
    }
    if (req->content_len < static_cast<int>(assets::MFD_HEADER_BYTES) ||
        static_cast<size_t>(req->content_len) > assets::MFD_MAX_CONTAINER_BYTES) {
        return send_close_error(req, "400 Bad Request", "text/plain; charset=utf-8",
                                "food pack size must be 24..2048 bytes");
    }

    const size_t total_len = static_cast<size_t>(req->content_len);
    size_t total_b = 0, used_b = 0;
    if (self->platform_.pet_store_usage(total_b, used_b) && total_b > 0) {
        const size_t free_b = (total_b > used_b) ? (total_b - used_b) : 0;
        const size_t needed_b = ((total_len + LFS_BLOCK_SIZE - 1u) & ~(LFS_BLOCK_SIZE - 1u)) + LFS_SAFETY_HEADROOM_BYTES;
        if (free_b < needed_b) {
            return send_close_error(req, "507 Insufficient Storage", "text/plain; charset=utf-8",
                                    "LittleFS storage low; delete unused plugins first");
        }
    }

    const bool allow_overwrite = parse_overwrite_query(req);
    std::unique_ptr<uint8_t[], games::MallocByteDeleter> buf(static_cast<uint8_t*>(std::malloc(total_len)));
    if (!buf) {
        return send_close_error(req, "503 Service Unavailable", "text/plain; charset=utf-8", "out of memory for food upload");
    }
    if (!recv_exact_with_deadline(req, buf.get(), total_len, 3000000LL)) {
        return send_close_error(req, "408 Request Timeout", "text/plain; charset=utf-8", "food upload timeout");
    }

    assets::FoodPack validated{};
    if (!assets::parse_mfd_pack(id, buf.get(), total_len, validated)) {
        buf.reset();
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid or corrupted .mfd food pack");
        return ESP_OK;
    }

    bool stale_or_busy = false;
    bool exists_unconfirmed = false;
    bool cap_exceeded = false;
    bool ok = false;
    if (self->app_mutex_) xSemaphoreTakeRecursive(self->app_mutex_, portMAX_DELAY);
    if (!self->is_session_gen_active(start_gen) ||
        !self->app_.wifi_portal_on() ||
        (self->ota_ && self->ota_->is_busy()) ||
        is_ota_pending_verify() ||
        !self->platform_.has_pet_store()) {
        stale_or_busy = true;
    } else {
        const bool replacing = (self->app_.foods().find_by_id(id) != nullptr);
        if (replacing && !allow_overwrite) {
            exists_unconfirmed = true;
        } else if (!replacing && self->app_.foods().external_count() >= assets::MAX_EXTERNAL_FOODS) {
            cap_exceeded = true;
        } else {
            ok = self->app_.install_food_mfd(id, buf.get(), total_len, allow_overwrite, &exists_unconfirmed);
        }
    }
    if (self->app_mutex_) xSemaphoreGiveRecursive(self->app_mutex_);
    buf.reset();

    if (stale_or_busy) {
        return send_close_error(req, "409 Conflict", "text/plain; charset=utf-8",
                                "Portal session changed or OTA busy; food upload aborted");
    }
    if (exists_unconfirmed) {
        char esc_id[32];
        json_escape_to_buf(esc_id, sizeof(esc_id), id.c_str());
        char conflict_json[144];
        std::snprintf(conflict_json, sizeof(conflict_json),
                      "{\"ok\":false,\"exists\":true,\"id\":\"%s\",\"error\":\"food already exists; confirm overwrite\"}",
                      esc_id);
        return send_close_error(req, "409 Conflict", "application/json", conflict_json);
    }
    if (cap_exceeded) {
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "food catalog full (max 32 external foods)");
        return ESP_OK;
    }
    if (!ok) {
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "failed to persist food pack");
        return ESP_OK;
    }

    char esc_id[32];
    char esc_label[16];
    json_escape_to_buf(esc_id, sizeof(esc_id), id.c_str());
    json_escape_to_buf(esc_label, sizeof(esc_label), validated.meta.label.c_str());
    char resp[128];
    std::snprintf(resp, sizeof(resp), "{\"ok\":true,\"id\":\"%s\",\"label\":\"%s\"}", esc_id, esc_label);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, resp);
}

esp_err_t WifiPortal::handle_delete_food(httpd_req_t* req) {
    if (reject_nonempty_body(req)) return ESP_FAIL;
    auto* self = static_cast<WifiPortal*>(req->user_ctx);
    uint32_t start_gen = 0;
    if (!verify_session_token(self, req, &start_gen)) {
        return ESP_FAIL;
    }
    if (reject_if_ota_busy(self, req, false)) return ESP_OK;
    if (is_ota_pending_verify()) {
        return send_close_error(req, "409 Conflict", "text/plain; charset=utf-8",
                                "Firmware verification pending; food delete blocked");
    }
    if (!self->platform_.has_pet_store()) {
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "LittleFS /pets not mounted");
        return ESP_OK;
    }
    const std::string path = strip_query(req->uri);
    constexpr const char* PREFIX = "/api/foods/";
    if (path.rfind(PREFIX, 0) != 0) {
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad path");
        return ESP_OK;
    }
    const std::string id = to_lower_copy(path.substr(std::strlen(PREFIX)));
    if (assets::is_reserved_food_id(id)) {
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "built-in food cannot be deleted");
        return ESP_OK;
    }
    if (!assets::is_strict_food_id(id)) {
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid food id");
        return ESP_OK;
    }

    bool stale = false;
    bool ok = false;
    if (self->app_mutex_) xSemaphoreTakeRecursive(self->app_mutex_, portMAX_DELAY);
    if (!self->is_session_gen_active(start_gen) || !self->app_.wifi_portal_on() ||
        (self->ota_ && self->ota_->is_busy()) || is_ota_pending_verify()) {
        stale = true;
    } else {
        ok = self->app_.remove_food(id);
    }
    if (self->app_mutex_) xSemaphoreGiveRecursive(self->app_mutex_);

    if (stale) {
        return send_close_error(req, "409 Conflict", "text/plain; charset=utf-8", "Portal session changed or OTA busy");
    }

    if (!ok) {
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "food not found or delete failed");
        return ESP_OK;
    }
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, "{\"ok\":true}");
}

esp_err_t WifiPortal::handle_get_games(httpd_req_t* req) {
    if (reject_nonempty_body(req)) return ESP_FAIL;
    auto* self = static_cast<WifiPortal*>(req->user_ctx);
    if (!verify_session_token(self, req)) {
        return ESP_FAIL;
    }
    std::string json;
    json.reserve(1024);

    size_t total_b = 0, used_b = 0;
    self->platform_.pet_store_usage(total_b, used_b);
    const bool storage_ok = self->platform_.has_pet_store();

    if (self->app_mutex_) xSemaphoreTakeRecursive(self->app_mutex_, portMAX_DELAY);
    const auto& all = self->app_.games().entries();
    char hdr_buf[128];
    std::snprintf(
        hdr_buf, sizeof(hdr_buf),
        "{\"storage_ok\":%s,\"used_bytes\":%u,\"total_bytes\":%u,\"games\":[",
        storage_ok ? "true" : "false",
        static_cast<unsigned>(used_b),
        static_cast<unsigned>(total_b)
    );
    json += hdr_buf;
    for (size_t i = 0; i < all.size(); ++i) {
        if (i > 0) json += ',';
        char crc_hex[10]{};
        if (!all[i].built_in && all[i].is_mgm) {
            std::snprintf(crc_hex, sizeof(crc_hex), "%08x", static_cast<unsigned>(all[i].crc32));
        }
        char item[352];
        std::snprintf(
            item, sizeof(item),
            "{\"id\":\"%s\",\"label\":\"%s\",\"built_in\":%s,\"is_mgm\":%s,"
            "\"faulted\":%s,\"fault_reason\":\"%s\",\"icon_w\":%u,\"icon_h\":%u,"
            "\"sprites\":%u,\"code_size\":%u,\"crc32\":\"%s\"}",
            json_escape(all[i].id).c_str(),
            json_escape(all[i].label).c_str(),
            all[i].built_in ? "true" : "false",
            all[i].is_mgm ? "true" : "false",
            all[i].faulted ? "true" : "false",
            json_escape(all[i].fault_reason.c_str()).c_str(),
            static_cast<unsigned>(all[i].icon_w),
            static_cast<unsigned>(all[i].icon_h),
            static_cast<unsigned>(all[i].sprite_count),
            static_cast<unsigned>(all[i].code_size),
            crc_hex
        );
        json += item;
    }
    json += "]}";
    if (self->app_mutex_) xSemaphoreGiveRecursive(self->app_mutex_);

    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, json.c_str(), static_cast<ssize_t>(json.size()));
}

esp_err_t WifiPortal::handle_put_game(httpd_req_t* req) {
    auto* self = static_cast<WifiPortal*>(req->user_ctx);
    uint32_t start_gen = 0;
    if (!verify_session_token(self, req, &start_gen)) {
        return ESP_FAIL;
    }
    if (reject_if_ota_busy(self, req, true)) return ESP_FAIL;
    if (is_ota_pending_verify()) {
        return send_close_error(req, "409 Conflict", "text/plain; charset=utf-8",
                                "Firmware verification pending; game upload blocked");
    }
    if (!self->platform_.has_pet_store()) {
        return send_close_error(req, "500 Internal Server Error", "text/plain; charset=utf-8",
                                "LittleFS /pets not mounted");
    }
    const std::string path = strip_query(req->uri);
    constexpr const char* PREFIX = "/api/games/";
    if (path.rfind(PREFIX, 0) != 0) {
        return send_close_error(req, "400 Bad Request", "text/plain; charset=utf-8", "bad path");
    }
    const std::string id = to_lower_copy(path.substr(std::strlen(PREFIX)));
    if (!games::is_strict_game_id(id)) {
        return send_close_error(req, "400 Bad Request", "text/plain; charset=utf-8",
                                "invalid game id (use 1..15 [a-z0-9_-])");
    }
    if (games::is_reserved_game_id(id)) {
        return send_close_error(req, "403 Forbidden", "text/plain; charset=utf-8",
                                "built-in game id cannot be overwritten");
    }
    if (req->content_len < static_cast<int>(games::MGM_HEADER_BYTES) ||
        static_cast<size_t>(req->content_len) > games::MGM_MAX_BYTES) {
        return send_close_error(req, "400 Bad Request", "text/plain; charset=utf-8",
                                "game pack size must be 32..8192 bytes");
    }

    const size_t total_len = static_cast<size_t>(req->content_len);
    size_t total_b = 0, used_b = 0;
    if (self->platform_.pet_store_usage(total_b, used_b) && total_b > 0) {
        const size_t free_b = (total_b > used_b) ? (total_b - used_b) : 0;
        const size_t needed_b = ((total_len + LFS_BLOCK_SIZE - 1u) & ~(LFS_BLOCK_SIZE - 1u)) + LFS_SAFETY_HEADROOM_BYTES;
        if (free_b < needed_b) {
            return send_close_error(req, "507 Insufficient Storage", "text/plain; charset=utf-8",
                                    "LittleFS storage low; delete unused plugins first");
        }
    }

    const bool allow_overwrite = parse_overwrite_query(req);
    games::MgmRawBuffer buf{};
    if (!buf.allocate(total_len)) {
        return send_close_error(req, "503 Service Unavailable", "text/plain; charset=utf-8", "out of memory for game upload");
    }
    if (!recv_exact_with_deadline(req, buf.data.get(), buf.size, 5000000LL)) {
        return send_close_error(req, "408 Request Timeout", "text/plain; charset=utf-8", "game upload timeout");
    }

    // Static header + CRC32 + bytecode verification OUTSIDE app_mutex_
    // (zero bytecode execution, zero full-pack copy, and zero std::string heap allocation for error/response!).
    games::MgmMeta validated_meta{};
    const char* val_err = nullptr;
    if (!games::validate_mgm_binary_cstr(id, buf.data.get(), buf.size, validated_meta, &val_err)) {
        buf.reset();  // Free upload buffer before sending HTTP 400
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, val_err ? val_err : "invalid .mgm game pack");
        return ESP_OK;
    }

    bool stale_or_busy = false;
    bool exists_unconfirmed = false;
    bool cap_exceeded = false;
    bool ok = false;
    if (self->app_mutex_) xSemaphoreTakeRecursive(self->app_mutex_, portMAX_DELAY);
    if (!self->is_session_gen_active(start_gen) ||
        !self->app_.wifi_portal_on() ||
        (self->ota_ && self->ota_->is_busy()) ||
        is_ota_pending_verify() ||
        !self->platform_.has_pet_store()) {
        stale_or_busy = true;
    } else {
        const bool replacing = (self->app_.games().find_by_id(id) != nullptr);
        if (replacing && !allow_overwrite) {
            exists_unconfirmed = true;
        } else if (!replacing && self->app_.games().external_count() >= games::MAX_EXTERNAL_GAMES) {
            cap_exceeded = true;
        } else {
            ok = self->app_.install_game_mgm(id, buf.data.get(), buf.size, nullptr, allow_overwrite, &exists_unconfirmed);
        }
    }
    if (self->app_mutex_) xSemaphoreGiveRecursive(self->app_mutex_);
    buf.reset();  // Release upload buffer immediately after commit/abort

    if (stale_or_busy) {
        return send_close_error(req, "409 Conflict", "text/plain; charset=utf-8",
                                "Portal session changed or OTA busy; game upload aborted");
    }
    if (exists_unconfirmed) {
        char esc_id[32];
        json_escape_to_buf(esc_id, sizeof(esc_id), id.c_str());
        char conflict_json[144];
        std::snprintf(conflict_json, sizeof(conflict_json),
                      "{\"ok\":false,\"exists\":true,\"id\":\"%s\",\"error\":\"game already exists; confirm overwrite\"}",
                      esc_id);
        return send_close_error(req, "409 Conflict", "application/json", conflict_json);
    }
    if (cap_exceeded) {
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "game catalog full (max 16 external games)");
        return ESP_OK;
    }
    if (!ok) {
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "failed to persist game pack");
        return ESP_OK;
    }

    char esc_id[32];
    char esc_label[16];
    json_escape_to_buf(esc_id, sizeof(esc_id), id.c_str());
    json_escape_to_buf(esc_label, sizeof(esc_label), validated_meta.label.c_str());
    char resp[128];
    std::snprintf(resp, sizeof(resp), "{\"ok\":true,\"id\":\"%s\",\"label\":\"%s\"}", esc_id, esc_label);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, resp);
}

esp_err_t WifiPortal::handle_delete_game(httpd_req_t* req) {
    if (reject_nonempty_body(req)) return ESP_FAIL;
    auto* self = static_cast<WifiPortal*>(req->user_ctx);
    uint32_t start_gen = 0;
    if (!verify_session_token(self, req, &start_gen)) {
        return ESP_FAIL;
    }
    if (reject_if_ota_busy(self, req, false)) return ESP_OK;
    if (is_ota_pending_verify()) {
        return send_close_error(req, "409 Conflict", "text/plain; charset=utf-8",
                                "Firmware verification pending; game delete blocked");
    }
    if (!self->platform_.has_pet_store()) {
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "LittleFS /pets not mounted");
        return ESP_OK;
    }
    const std::string path = strip_query(req->uri);
    constexpr const char* PREFIX = "/api/games/";
    if (path.rfind(PREFIX, 0) != 0) {
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad path");
        return ESP_OK;
    }
    const std::string id = to_lower_copy(path.substr(std::strlen(PREFIX)));
    if (games::is_reserved_game_id(id)) {
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "built-in game cannot be deleted");
        return ESP_OK;
    }
    if (!games::is_strict_game_id(id)) {
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid game id");
        return ESP_OK;
    }

    bool stale = false;
    bool ok = false;
    if (self->app_mutex_) xSemaphoreTakeRecursive(self->app_mutex_, portMAX_DELAY);
    if (!self->is_session_gen_active(start_gen) || !self->app_.wifi_portal_on() ||
        (self->ota_ && self->ota_->is_busy()) || is_ota_pending_verify()) {
        stale = true;
    } else {
        ok = self->app_.remove_game(id);
    }
    if (self->app_mutex_) xSemaphoreGiveRecursive(self->app_mutex_);

    if (stale) {
        return send_close_error(req, "409 Conflict", "text/plain; charset=utf-8", "Portal session changed or OTA busy");
    }

    if (!ok) {
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "game not found or delete failed");
        return ESP_OK;
    }
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, "{\"ok\":true}");
}

esp_err_t WifiPortal::handle_post_time(httpd_req_t* req) {
    auto* self = static_cast<WifiPortal*>(req->user_ctx);
    uint32_t start_gen = 0;
    if (!verify_session_token(self, req, &start_gen)) {
        return ESP_FAIL;
    }
    if (reject_if_ota_busy(self, req, true)) return ESP_FAIL;
    if (req->content_len <= 0 || req->content_len > 384) {
        return send_close_error(req, "400 Bad Request", "text/plain; charset=utf-8", "bad payload size");
    }
    char buf[385]{};
    const size_t body_len = static_cast<size_t>(req->content_len);
    if (!recv_exact_with_deadline(req, reinterpret_cast<uint8_t*>(buf), body_len, 3000000LL)) {
        return send_close_error(req, "408 Request Timeout", "text/plain; charset=utf-8", "time sync read timeout");
    }
    const std::string body(buf, body_len);
    int64_t epoch_sec = 0;
    int64_t tz_min = 480;
    if (!parse_json_int64(body, "epoch_sec", epoch_sec) || epoch_sec < 1700000000LL) {
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid epoch_sec");
        return ESP_OK;
    }
    parse_json_int64(body, "tz_offset_min", tz_min);
    tz_min = std::clamp<int64_t>(tz_min, -720, 840);

    const std::time_t local_t = static_cast<std::time_t>(epoch_sec + tz_min * 60LL);
    std::tm lt{};
    gmtime_r(&local_t, &lt);

    bool stale = false;
    bool tz_changed = false;
    if (self->app_mutex_) xSemaphoreTakeRecursive(self->app_mutex_, portMAX_DELAY);
    if (!self->is_session_gen_active(start_gen) || !self->app_.wifi_portal_on() ||
        (self->ota_ && self->ota_->is_busy())) {
        stale = true;
    } else {
        tz_changed = (self->app_.tz_offset_min() != static_cast<int16_t>(tz_min));
        self->platform_.set_clock(
            static_cast<uint64_t>(epoch_sec),
            static_cast<uint8_t>(lt.tm_hour),
            static_cast<uint8_t>(lt.tm_min),
            static_cast<int16_t>(tz_min)
        );
        self->app_.rebase_clock_cursor(static_cast<uint64_t>(epoch_sec));
        if (tz_changed) {
            self->app_.set_tz_offset_min(static_cast<int16_t>(tz_min));
            if (!is_ota_pending_verify()) {
                self->app_.save_now();
            }
        }
    }
    if (self->app_mutex_) xSemaphoreGiveRecursive(self->app_mutex_);

    if (stale) {
        return send_close_error(req, "409 Conflict", "text/plain; charset=utf-8", "Portal session changed or OTA busy");
    }

    ESP_LOGI(TAG, "Phone synced RTC epoch=%lld tz=%+d min (tz_changed=%d)",
             static_cast<long long>(epoch_sec), static_cast<int>(tz_min), tz_changed ? 1 : 0);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, "{\"ok\":true}");
}

esp_err_t WifiPortal::handle_get_wifi(httpd_req_t* req) {
    if (reject_nonempty_body(req)) return ESP_FAIL;
    auto* self = static_cast<WifiPortal*>(req->user_ctx);
    if (!verify_session_token(self, req)) {
        return ESP_FAIL;
    }
    bool sta_conn = false;
    bool sta_ing = false;
    char ssid_buf[33]{};
    char ip_buf[16]{};
    portENTER_CRITICAL(&self->state_mux_);
    sta_conn = self->sta_connected_;
    sta_ing = self->sta_connecting_;
    std::memcpy(ssid_buf, self->saved_ssid_, sizeof(ssid_buf));
    std::memcpy(ip_buf, self->sta_ip_, sizeof(ip_buf));
    portEXIT_CRITICAL(&self->state_mux_);
    ssid_buf[sizeof(ssid_buf) - 1] = '\0';
    ip_buf[sizeof(ip_buf) - 1] = '\0';
    const std::string ssid(ssid_buf);
    const std::string ip(ip_buf);

    wifi_ap_record_t ap{};
    const bool has_rssi = sta_conn && (esp_wifi_sta_get_ap_info(&ap) == ESP_OK);

    std::string json = "{\"mode\":\"";
    json += ssid.empty() ? "ap" : "apsta";
    json += "\",\"sta_connected\":";
    json += sta_conn ? "true" : "false";
    json += ",\"sta_connecting\":";
    json += sta_ing ? "true" : "false";
    json += ",\"saved_ssid\":\"" + json_escape(ssid) + "\"";
    json += ",\"sta_ip\":\"" + json_escape(ip) + "\"";
    json += ",\"ap_ip\":\"";
    json += AP_IP;
    json += "\",\"rssi\":";
    if (has_rssi) {
        char rbuf[16];
        std::snprintf(rbuf, sizeof(rbuf), "%d", static_cast<int>(ap.rssi));
        json += rbuf;
    } else {
        json += "null";
    }
    json += "}";

    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, json.c_str(), static_cast<ssize_t>(json.size()));
}

esp_err_t WifiPortal::handle_scan_wifi(httpd_req_t* req) {
    if (reject_nonempty_body(req)) return ESP_FAIL;
    auto* self = static_cast<WifiPortal*>(req->user_ctx);
    if (!verify_session_token(self, req)) {
        return ESP_FAIL;
    }
    if (reject_if_ota_busy(self, req, false)) return ESP_OK;
    if (!self->wifi_op_mutex_) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "wifi mutex missing");
        return ESP_OK;
    }

    xSemaphoreTake(self->wifi_op_mutex_, portMAX_DELAY);
    bool connecting = false;
    portENTER_CRITICAL(&self->state_mux_);
    connecting = self->sta_connecting_;
    portEXIT_CRITICAL(&self->state_mux_);
    if (connecting) {
        xSemaphoreGive(self->wifi_op_mutex_);
        httpd_resp_set_status(req, "409 Conflict");
        httpd_resp_set_type(req, "text/plain");
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        httpd_resp_send(req, "Wi-Fi is connecting, retry in a moment", HTTPD_RESP_USE_STRLEN);
        return ESP_OK;
    }

    wifi_mode_t orig_mode = WIFI_MODE_AP;
    const bool mode_ok = (esp_wifi_get_mode(&orig_mode) == ESP_OK);
    bool temp_apsta = false;
    if (mode_ok && orig_mode == WIFI_MODE_AP) {
        if (esp_wifi_set_mode(WIFI_MODE_APSTA) == ESP_OK) {
            const esp_err_t bw_err = esp_wifi_set_bandwidth(WIFI_IF_STA, WIFI_BW_HT20);
            if (bw_err != ESP_OK) {
                ESP_LOGW(TAG, "esp_wifi_set_bandwidth(scan STA, HT20) failed: %s", esp_err_to_name(bw_err));
            }
            temp_apsta = true;
        }
    }

    wifi_scan_config_t sc{};
    sc.show_hidden = false;
    sc.scan_type = WIFI_SCAN_TYPE_ACTIVE;
    sc.scan_time.active.min = 80;
    sc.scan_time.active.max = 180;
    const esp_err_t scan_err = esp_wifi_scan_start(&sc, true);

    struct NetItem {
        std::string ssid;
        int rssi;
        uint8_t ch;
        bool open;
    };
    std::vector<NetItem> nets;
    esp_err_t rec_err = ESP_OK;
    if (scan_err == ESP_OK) {
        uint16_t ap_num = 24;
        std::vector<wifi_ap_record_t> recs(ap_num);
        rec_err = esp_wifi_scan_get_ap_records(&ap_num, recs.data());
        if (rec_err == ESP_OK) {
            for (uint16_t i = 0; i < ap_num; ++i) {
                const char* raw = reinterpret_cast<const char*>(recs[i].ssid);
                const size_t slen = strnlen(raw, sizeof(recs[i].ssid));
                if (slen == 0) continue;
                std::string s(raw, slen);
                auto it = std::find_if(nets.begin(), nets.end(), [&](const NetItem& x) { return x.ssid == s; });
                if (it != nets.end()) {
                    if (recs[i].rssi > it->rssi) {
                        it->rssi = recs[i].rssi;
                        it->ch = recs[i].primary;
                        it->open = (recs[i].authmode == WIFI_AUTH_OPEN);
                    }
                } else {
                    nets.push_back({std::move(s), recs[i].rssi, recs[i].primary, recs[i].authmode == WIFI_AUTH_OPEN});
                }
            }
            std::sort(nets.begin(), nets.end(), [](const NetItem& a, const NetItem& b) {
                return a.rssi > b.rssi;
            });
            if (nets.size() > 15) nets.resize(15);
        } else {
            ESP_LOGW(TAG, "esp_wifi_scan_get_ap_records failed (%s); clearing AP list", esp_err_to_name(rec_err));
            esp_wifi_clear_ap_list();
        }
    }

    if (temp_apsta) {
        esp_wifi_set_mode(WIFI_MODE_AP);
    }
    xSemaphoreGive(self->wifi_op_mutex_);

    if (scan_err != ESP_OK || rec_err != ESP_OK) {
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                            scan_err != ESP_OK ? "wifi scan failed" : "wifi scan read failed");
        return ESP_OK;
    }

    std::string json = "{\"networks\":[";
    for (size_t i = 0; i < nets.size(); ++i) {
        if (i > 0) json += ',';
        char tail[64];
        std::snprintf(tail, sizeof(tail), ",\"rssi\":%d,\"ch\":%u,\"open\":%s}",
                      nets[i].rssi, static_cast<unsigned>(nets[i].ch), nets[i].open ? "true" : "false");
        json += "{\"ssid\":\"" + json_escape(nets[i].ssid) + "\"";
        json += tail;
    }
    json += "]}";

    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, json.c_str(), static_cast<ssize_t>(json.size()));
}

esp_err_t WifiPortal::handle_post_wifi(httpd_req_t* req) {
    auto* self = static_cast<WifiPortal*>(req->user_ctx);
    uint32_t start_gen = 0;
    if (!verify_session_token(self, req, &start_gen)) {
        return ESP_FAIL;
    }
    if (reject_if_ota_busy(self, req, true)) return ESP_FAIL;
    if (is_ota_pending_verify()) {
        return send_close_error(req, "409 Conflict", "text/plain; charset=utf-8",
                                "Firmware verification pending; Wi-Fi config save blocked");
    }
    if (req->content_len <= 0 || req->content_len > 384) {
        return send_close_error(req, "400 Bad Request", "text/plain; charset=utf-8", "bad payload size");
    }
    char buf[385]{};
    const size_t body_len = static_cast<size_t>(req->content_len);
    if (!recv_exact_with_deadline(req, reinterpret_cast<uint8_t*>(buf), body_len, 3000000LL)) {
        return send_close_error(req, "408 Request Timeout", "text/plain; charset=utf-8", "wifi config read timeout");
    }
    const std::string body(buf, body_len);
    std::string ssid;
    std::string pass;
    if (!parse_json_string(body, "ssid", ssid) || ssid.empty() || ssid.size() > 32) {
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid ssid (1..32 bytes)");
        return ESP_OK;
    }
    parse_json_string(body, "password", pass);
    if (pass.size() > 64 || (!pass.empty() && pass.size() < 8)) {
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "password must be empty (open) or 8..64 chars");
        return ESP_OK;
    }

    // Apply STA driver config FIRST (under wifi_op_mutex_ -> state_mux_ with start_gen check) so a
    // driver-rejected config can NEVER overwrite valid NVS credentials!
    if (!self->apply_sta_config_and_connect(ssid, pass, start_gen)) {
        if (!self->is_session_gen_active(start_gen)) {
            return send_close_error(req, "409 Conflict", "text/plain; charset=utf-8", "Portal session changed or OTA busy");
        }
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "wifi apply/connect failed");
        return ESP_OK;
    }

    // Only persist to NVS AFTER driver accepted the config, serialized strictly against portal exit
    // (revoke_session() runs under app_mutex_) via documented lock order app_mutex_ -> nvs_io_mutex().
    bool stale = false;
    bool saved = false;
    if (self->app_mutex_) xSemaphoreTakeRecursive(self->app_mutex_, portMAX_DELAY);
    if (!self->is_session_gen_active(start_gen) || !self->app_.wifi_portal_on() ||
        (self->ota_ && self->ota_->is_busy()) || is_ota_pending_verify()) {
        stale = true;
    } else {
        saved = self->save_wifi_creds(ssid, pass);
    }
    if (self->app_mutex_) xSemaphoreGiveRecursive(self->app_mutex_);

    if (stale) {
        return send_close_error(req, "409 Conflict", "text/plain; charset=utf-8", "Portal session closed before NVS save");
    }
    if (!saved) {
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "nvs save failed");
        return ESP_OK;
    }

    ESP_LOGI(TAG, "Saved home Wi-Fi '%s'; joining LAN in background", ssid.c_str());
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, "{\"ok\":true}");
}

esp_err_t WifiPortal::handle_delete_wifi(httpd_req_t* req) {
    if (reject_nonempty_body(req)) return ESP_FAIL;
    auto* self = static_cast<WifiPortal*>(req->user_ctx);
    uint32_t start_gen = 0;
    if (!verify_session_token(self, req, &start_gen)) {
        return ESP_FAIL;
    }
    if (reject_if_ota_busy(self, req, false)) return ESP_OK;
    if (is_ota_pending_verify()) {
        return send_close_error(req, "409 Conflict", "text/plain; charset=utf-8",
                                "Firmware verification pending; Wi-Fi config clear blocked");
    }
    if (!self->wifi_op_mutex_) {
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "wifi mutex missing");
        return ESP_OK;
    }

    // Serialize NVS credential erase strictly against portal exit under app_mutex_ -> nvs_io_mutex().
    bool stale = false;
    bool cleared = false;
    if (self->app_mutex_) xSemaphoreTakeRecursive(self->app_mutex_, portMAX_DELAY);
    if (!self->is_session_gen_active(start_gen) || !self->app_.wifi_portal_on() ||
        (self->ota_ && self->ota_->is_busy()) || is_ota_pending_verify()) {
        stale = true;
    } else {
        cleared = self->clear_wifi_creds();
    }
    if (self->app_mutex_) xSemaphoreGiveRecursive(self->app_mutex_);

    if (stale) {
        return send_close_error(req, "409 Conflict", "text/plain; charset=utf-8", "Portal session changed or OTA busy");
    }
    if (!cleared) {
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "nvs erase failed");
        return ESP_OK;
    }

    xSemaphoreTake(self->wifi_op_mutex_, portMAX_DELAY);
    if (!self->is_session_gen_active(start_gen) || (self->ota_ && self->ota_->is_busy())) {
        xSemaphoreGive(self->wifi_op_mutex_);
        return send_close_error(req, "409 Conflict", "text/plain; charset=utf-8", "Portal session closed during Wi-Fi clear");
    }
    portENTER_CRITICAL(&self->state_mux_);
    const bool was_sta = self->sta_connected_ || self->sta_connecting_;
    self->sta_desired_ = false;
    self->sta_suppress_disconnect_ = was_sta;
    self->sta_reconnect_deferred_ = false;
    self->sta_connected_ = false;
    self->sta_connecting_ = false;
    self->sta_ip_[0] = '\0';
    portEXIT_CRITICAL(&self->state_mux_);

    if (was_sta) {
        esp_wifi_disconnect();
    }
    const esp_err_t mode_err = esp_wifi_set_mode(WIFI_MODE_AP);
    xSemaphoreGive(self->wifi_op_mutex_);

    if (mode_err != ESP_OK) {
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "wifi mode switch failed");
        return ESP_OK;
    }
    ESP_LOGI(TAG, "Cleared home Wi-Fi credentials; switched to pure WPA2 SoftAP mode");
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, "{\"ok\":true}");
}

void WifiPortal::resume_deferred_sta_reconnect() {
    if (!wifi_op_mutex_ || (ota_ && ota_->is_busy())) return;
    xSemaphoreTake(wifi_op_mutex_, portMAX_DELAY);
    bool need_reconnect = false;
    portENTER_CRITICAL(&state_mux_);
    if (running_ && sta_reconnect_deferred_ && sta_desired_ &&
        !sta_connected_ && !sta_connecting_ && saved_ssid_len_ > 0) {
        sta_reconnect_deferred_ = false;
        sta_connecting_ = true;
        need_reconnect = true;
    }
    portEXIT_CRITICAL(&state_mux_);
    if (need_reconnect) {
        ESP_LOGI(TAG, "Resuming deferred STA reconnect after OTA/portal idle");
        const esp_err_t conn_err = esp_wifi_connect();
        if (conn_err != ESP_OK) {
            ESP_LOGW(TAG, "Deferred STA reconnect failed (%s)", esp_err_to_name(conn_err));
            portENTER_CRITICAL(&state_mux_);
            sta_connecting_ = false;
            portEXIT_CRITICAL(&state_mux_);
        }
    }
    xSemaphoreGive(wifi_op_mutex_);
}

esp_err_t WifiPortal::handle_get_save(httpd_req_t* req) {
    if (reject_nonempty_body(req)) return ESP_FAIL;
    auto* self = static_cast<WifiPortal*>(req->user_ctx);
    if (!verify_session_token(self, req)) {
        return ESP_FAIL;
    }
    if (reject_if_ota_busy(self, req, false)) return ESP_OK;

    uint8_t buf[MSAV_V1_TOTAL_BYTES]{};
    size_t out_len = 0;
    bool ok = false;
    if (self->app_mutex_) xSemaphoreTakeRecursive(self->app_mutex_, portMAX_DELAY);
    ok = self->app_.export_save_msav(buf, sizeof(buf), out_len);
    if (self->app_mutex_) xSemaphoreGiveRecursive(self->app_mutex_);

    if (!ok || out_len == 0) {
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "save export failed");
        return ESP_OK;
    }
    httpd_resp_set_type(req, "application/octet-stream");
    httpd_resp_set_hdr(req, "Content-Disposition", "attachment; filename=\"mochibit_save.msav\"");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, reinterpret_cast<const char*>(buf), static_cast<ssize_t>(out_len));
}

esp_err_t WifiPortal::handle_post_save(httpd_req_t* req) {
    auto* self = static_cast<WifiPortal*>(req->user_ctx);
    uint32_t start_gen = 0;
    if (!verify_session_token(self, req, &start_gen)) {
        return ESP_FAIL;
    }
    if (reject_if_ota_busy(self, req, true)) return ESP_FAIL;
    if (is_ota_pending_verify()) {
        return send_close_error(req, "409 Conflict", "text/plain; charset=utf-8",
                                "Firmware verification pending; save import blocked");
    }
    if (req->content_len <= 0) {
        return send_close_error(req, "411 Length Required", "text/plain; charset=utf-8",
                                "Content-Length required");
    }
    const size_t body_len = static_cast<size_t>(req->content_len);
    if (body_len < MSAV_HEADER_BYTES || body_len > MSAV_MAX_FILE_BYTES) {
        return send_close_error(req, "400 Bad Request", "text/plain; charset=utf-8",
                                "invalid .msav file size");
    }

    uint8_t buf[MSAV_MAX_FILE_BYTES]{};
    if (!recv_exact_with_deadline(req, buf, body_len, 3000000LL)) {
        return send_close_error(req, "408 Request Timeout", "text/plain; charset=utf-8", "save upload timeout");
    }

    SaveBackupData parsed{};
    const MsavDecodeStatus dec = decode_save_msav(buf, body_len, parsed);
    if (dec != MsavDecodeStatus::Ok) {
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid or corrupted .msav backup");
        return ESP_OK;
    }

    bool eligible = true;
    TamagotchiApp::SaveImportResult res{};
    if (self->app_mutex_) xSemaphoreTakeRecursive(self->app_mutex_, portMAX_DELAY);
    if (!self->is_session_gen_active(start_gen) ||
        !self->app_.wifi_portal_on() ||
        (self->ota_ && self->ota_->is_busy()) ||
        is_ota_pending_verify()) {
        eligible = false;
    } else {
        res = self->app_.import_save_backup(parsed);
    }
    if (self->app_mutex_) xSemaphoreGiveRecursive(self->app_mutex_);

    if (!eligible) {
        return send_close_error(req, "409 Conflict", "text/plain; charset=utf-8",
                                "Portal exited or OTA busy; save import aborted");
    }
    if (res.status == TamagotchiApp::SaveImportStatus::StorageError) {
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "NVS save write failed");
        return ESP_OK;
    }
    if (res.status != TamagotchiApp::SaveImportStatus::Ok) {
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid save backup");
        return ESP_OK;
    }

    char resp_json[224];
    std::snprintf(
        resp_json, sizeof(resp_json),
        "{\"ok\":true,\"species\":\"%s\",\"desired_species\":\"%s\",\"fallback_species\":%s,\"generation\":%u,\"stage\":%u}",
        json_escape(res.species_id).c_str(),
        json_escape(res.desired_species_id).c_str(),
        res.fallback_species ? "true" : "false",
        static_cast<unsigned>(res.generation),
        static_cast<unsigned>(res.stage)
    );
    ESP_LOGI(TAG, "Imported .msav backup: active=%s desired=%s fallback=%d gen=%u stage=%u",
             res.species_id, res.desired_species_id, res.fallback_species ? 1 : 0,
             static_cast<unsigned>(res.generation), static_cast<unsigned>(res.stage));
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, resp_json);
}

esp_err_t WifiPortal::handle_post_ota(httpd_req_t* req) {
    auto* self = static_cast<WifiPortal*>(req->user_ctx);
    uint32_t start_gen = 0;
    if (!verify_session_token(self, req, &start_gen)) {
        return ESP_FAIL;
    }
    if (!self->ota_) {
        return send_close_error(req, "501 Not Implemented", "text/plain; charset=utf-8", "OTA not enabled");
    }
    if (is_ota_pending_verify()) {
        return send_close_error(req, "409 Conflict", "text/plain; charset=utf-8",
                                "Firmware verification pending or unknown; OTA blocked");
    }
    if (self->ota_->is_busy()) {
        return send_close_error(req, "409 Conflict", "text/plain; charset=utf-8", "OTA update in progress");
    }
    auto commit_gate = [self, start_gen]() -> bool {
        if (is_ota_pending_verify()) return false;
        bool ok = false;
        if (self->app_mutex_) xSemaphoreTakeRecursive(self->app_mutex_, portMAX_DELAY);
        ok = self->is_session_gen_active(start_gen) && self->app_.wifi_portal_on();
        if (self->app_mutex_) xSemaphoreGiveRecursive(self->app_mutex_);
        return ok;
    };
    const esp_err_t res = self->ota_->handle_post_ota(req, std::move(commit_gate));
    self->resume_deferred_sta_reconnect();
    return res;
}

} // namespace tama::esp32
