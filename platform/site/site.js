// ESP32-MochiBit 官网脚本：零依赖。
// 1) 点阵渲染器：用固件同款 glyph_5x7（core/render/bitmap_font.hpp）把文字/图标画成 SVG 点阵
// 2) Hero 屏幕轮播  3) 模拟器懒加载  4) 移动端菜单  5) 顶栏滚动态
(() => {
  'use strict';

  // ---------- 1. 点阵渲染器 ----------
  // 列优先、LSB 为顶行，与固件完全一致。由 core/render/bitmap_font.hpp 自动提取，勿手改。
  const GLYPHS = {"0":[62,81,73,69,62],"1":[0,66,127,64,0],"2":[66,97,81,73,70],"3":[33,65,69,75,49],"4":[24,20,18,127,16],"5":[39,69,69,69,57],"6":[60,74,73,73,48],"7":[1,113,9,5,3],"8":[54,73,73,73,54],"9":[6,73,73,41,30],":":[0,54,54,0,0],"%":[35,19,8,100,98],"/":[32,16,8,4,2],"-":[8,8,8,8,8],"+":[8,8,62,8,8],"!":[0,0,95,0,0],"?":[2,1,81,9,6],"<":[8,20,34,65,0],">":[0,65,34,20,8],".":[0,96,96,0,0],"A":[126,17,17,17,126],"B":[127,73,73,73,54],"C":[62,65,65,65,34],"D":[127,65,65,34,28],"E":[127,73,73,73,65],"F":[127,9,9,9,1],"G":[62,65,73,73,122],"H":[127,8,8,8,127],"I":[0,65,127,65,0],"J":[32,64,65,63,1],"K":[127,8,20,34,65],"L":[127,64,64,64,64],"M":[127,2,12,2,127],"N":[127,4,8,16,127],"O":[62,65,65,65,62],"P":[127,9,9,9,6],"Q":[62,65,81,33,94],"R":[127,9,25,41,70],"S":[70,73,73,73,49],"T":[1,1,127,1,1],"U":[63,64,64,64,63],"V":[31,32,64,32,31],"W":[63,64,56,64,63],"X":[99,20,8,20,99],"Y":[7,8,112,8,7],"Z":[97,81,73,69,67]," ":[0,0,0,0,0]};

  // 7×7 点阵图标（'#' 亮点）。新增图标保持 7×7。
  const ICONS = {
    egg:   ['..###..', '.#####.', '.#####.', '#.#.#.#', '##.#.##', '#######', '.#####.'],
    moon:  ['...###.', '..##...', '.##....', '.##....', '.##....', '..##...', '...###.'],
    note:  ['..####.', '..#..#.', '..#..#.', '..#..#.', '###.###', '###.###', '.......'],
    stick: ['..##...', '..##...', '...#...', '...#...', '.#####.', '#######', '#######'],
    up:    ['...#...', '..###..', '.#####.', '...#...', '...#...', '...#...', '..###..'],
    disk:  ['######.', '#.###.#', '#.###.#', '#######', '#.....#', '#.....#', '#######'],
    heart: ['.##.##.', '#######', '#######', '.#####.', '..###..', '...#...', '.......'],
  };

  const textToRows = (text) => {
    const cols = [];
    [...text.toUpperCase()].forEach((ch, i) => {
      if (i) cols.push(0);
      (GLYPHS[ch] || GLYPHS[' ']).forEach((c) => cols.push(c));
    });
    return Array.from({ length: 7 }, (_, y) => cols.map((c) => ((c >> y) & 1 ? '#' : '.')).join(''));
  };

  // pitch：点距(px)；off：熄灭点透明度（0 = 不画），模拟 AMOLED 底格
  const dotSVG = (rows, pitch, off) => {
    const w = rows[0].length, h = rows.length, d = pitch * 0.78, r = d * 0.22;
    let lit = '', dim = '';
    rows.forEach((row, y) => [...row].forEach((v, x) => {
      const rect = `<rect x="${(x * pitch).toFixed(2)}" y="${(y * pitch).toFixed(2)}" width="${d.toFixed(2)}" height="${d.toFixed(2)}" rx="${r.toFixed(2)}"/>`;
      if (v === '#') lit += rect; else if (off) dim += rect;
    }));
    return `<svg xmlns="http://www.w3.org/2000/svg" width="${w * pitch}" height="${h * pitch}" viewBox="0 0 ${w * pitch} ${h * pitch}" aria-hidden="true" focusable="false">` +
      (dim ? `<g fill="currentColor" opacity="${off}">${dim}</g>` : '') + `<g fill="currentColor">${lit}</g></svg>`;
  };

  // 用法：<span class="dm" data-dm="12:00" data-pitch="3" data-off="0.12">12:00</span>
  //       <span class="dm" data-dm-icon="egg" data-pitch="4"></span>
  document.querySelectorAll('[data-dm], [data-dm-icon]').forEach((el) => {
    const pitch = Number(el.dataset.pitch || 3);
    const off = Number(el.dataset.off || 0);
    const icon = el.dataset.dmIcon;
    const rows = icon ? ICONS[icon] : textToRows(el.dataset.dm);
    if (!rows) return;
    if (!icon) { el.setAttribute('role', 'img'); el.setAttribute('aria-label', el.dataset.dm); }
    el.innerHTML = dotSVG(rows, pitch, off);
  });

  // ---------- 2. Hero 屏幕轮播 ----------
  const shots = document.querySelectorAll('.screen-shot');
  if (shots.length > 1 && !matchMedia('(prefers-reduced-motion: reduce)').matches) {
    let i = 0;
    setInterval(() => {
      shots[i].classList.remove('on');
      i = (i + 1) % shots.length;
      shots[i].classList.add('on');
    }, 3200);
  }

  // ---------- 3. 模拟器懒加载 & 仓库预览路径适配 ----------
  // 仓库内预览（/platform/site/）时模拟器在 ../sim_web/，说明书在 ../../docs/manual/index.html；
  // Pages 部署后均位于同级 ./sim/ 与 ./manual/
  const isRepoPreview = location.pathname.includes('/platform/site/');
  const SIM_URL = isRepoPreview ? '../sim_web/index.html' : 'sim/';
  const SIM_EMBED_URL = `${SIM_URL}?embed=1`;
  const MANUAL_URL = isRepoPreview ? '../../docs/manual/index.html' : 'manual/';
  document.querySelectorAll('[data-sim-link]').forEach((a) => { a.href = SIM_URL; });
  document.querySelectorAll('[data-manual-link]').forEach((a) => { a.href = MANUAL_URL; });

  const frame = document.getElementById('simFrame');
  const facade = document.getElementById('simFacade');
  const start = document.getElementById('simStart');
  const cube = document.getElementById('simCube');
  let booted = false;
  const bootSim = () => {
    if (booted || !frame) return;
    booted = true;
    const iframe = document.createElement('iframe');
    iframe.className = 'sim-iframe';
    iframe.src = SIM_EMBED_URL;
    iframe.title = 'ESP32-MochiBit 纯净真机在线模拟器';
    iframe.allow = 'autoplay; fullscreen';
    iframe.setAttribute('allowtransparency', 'true');
    frame.appendChild(iframe);
    frame.classList.add('live');
    if (facade) facade.remove();
    iframe.focus({ preventScroll: true });
  };
  if (start) start.addEventListener('click', bootSim, { once: true });
  if (cube) {
    cube.addEventListener('click', bootSim, { once: true });
    cube.addEventListener('keydown', (e) => {
      if (e.key === 'Enter' || e.key === ' ') {
        e.preventDefault();
        bootSim();
      }
    });
  }

  // ---------- 4. 移动端菜单 ----------
  const toggle = document.querySelector('.nav-toggle');
  const links = document.getElementById('navLinks');
  if (toggle && links) {
    const set = (open) => { links.classList.toggle('open', open); toggle.setAttribute('aria-expanded', String(open)); };
    toggle.addEventListener('click', () => set(!links.classList.contains('open')));
    links.addEventListener('click', (e) => { if (e.target.closest('a')) set(false); });
  }

  // ---------- 5. 顶栏滚动态 ----------
  const nav = document.getElementById('nav');
  if (nav) {
    const onScroll = () => nav.classList.toggle('scrolled', window.scrollY > 8);
    window.addEventListener('scroll', onScroll, { passive: true });
    onScroll();
  }

  // ---------- 6. 部署环境读取最新 OTA 版本号 ----------
  if (!isRepoPreview) {
    fetch('ota/latest.json', { cache: 'no-store' })
      .then((r) => (r.ok ? r.json() : null))
      .then((data) => {
        const ver = data && data.version ? String(data.version).replace(/^v/, '') : '';
        if (!ver) return;
        document.querySelectorAll('[data-version]').forEach((el) => { el.textContent = `v${ver}`; });
      })
      .catch(() => {});
  }
})();
