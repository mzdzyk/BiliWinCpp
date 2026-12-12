/* ============================================================================
   BiliWinCpp · 前端逻辑（WebView2）
   宿主 <-> 页面：postMessage({cmd}) / addEventListener('message', e => e.data)
   ========================================================================== */

'use strict';

const bridge = window.chrome && window.chrome.webview;
const post = (payload) => {
  if (bridge) bridge.postMessage(payload);
  else console.log('[mock]', payload);
};

const $ = (id) => document.getElementById(id);
const $$ = (selector) => Array.from(document.querySelectorAll(selector));

const state = {
  page: 'home',
  prevPage: 'home',
  cookie: '',
  dir: '',
  logged: false,
  keyword: '',
  pageNo: 1,
  totalPages: 1,
  appendMode: false,   // 本次请求是"追加下一页"还是"新搜索"
  loadingMore: false,  // 防止滚动到底重复触发
  items: [],
  video: null,        // parse.ok 的完整负载
  pageIndex: 0,
  qn: 127,
  mode: 'muxed',
  qualities: [],
  downloading: false,
  lastFile: '',
  qrRequested: false,
  origin: 'search',   // 详情页来源，用于返回与导航高亮
};

const HISTORY_KEY = 'biliwin.history.v1';
const PREF_KEY = 'biliwin.prefs.v1';
const prefs = { mode: 'muxed', clipboard: true };

/* ---------------------------------------------------------------- 通用工具 */
function cn(value) {
  const n = Number(value) || 0;
  if (n >= 100000000) return (n / 100000000).toFixed(1).replace('.0', '') + '亿';
  if (n >= 10000) return (n / 10000).toFixed(1).replace('.0', '') + '万';
  return String(n);
}

function bytes(value) {
  const n = Number(value) || 0;
  if (n <= 0) return '—';
  const units = ['B', 'KB', 'MB', 'GB'];
  let i = 0;
  let v = n;
  while (v >= 1024 && i < units.length - 1) { v /= 1024; i += 1; }
  return (v < 10 ? v.toFixed(1) : Math.round(v)) + ' ' + units[i];
}

function dateText(seconds) {
  const n = Number(seconds) || 0;
  if (!n) return '—';
  const d = new Date(n * 1000);
  const pad = (x) => String(x).padStart(2, '0');
  return `${d.getFullYear()}-${pad(d.getMonth() + 1)}-${pad(d.getDate())}`;
}

function baseName(path) {
  if (!path) return '';
  const parts = path.split(/[\\/]/);
  return parts[parts.length - 1];
}

function coverOf(url, el, fallbackEl) {
  if (!el) return;
  // B 站 CDN 有防盗链，浏览器直接带本页 Referer 会被拒；置空 Referer 反而能正常取到
  el.referrerPolicy = 'no-referrer';
  el.onerror = () => {
    el.style.display = 'none';
    el.removeAttribute('src');
    if (fallbackEl) fallbackEl.style.display = 'flex';
  };
  el.onload = () => {
    el.style.display = 'block';
    if (fallbackEl) fallbackEl.style.display = 'none';
  };
  if (url) el.src = url;
  else el.dispatchEvent(new Event('error'));
}

/* ---------------------------------------------------------------- 状态条 */
function setStatus(text, kind) {
  $('statusText').textContent = text;
  $('statusPill').className = 'status-pill' + (kind ? ' is-' + kind : '');
}

let toastTimer = 0;
function toast(text) {
  const box = $('toast');
  box.textContent = text;
  box.classList.add('is-on');
  clearTimeout(toastTimer);
  toastTimer = setTimeout(() => box.classList.remove('is-on'), 2200);
}

/* ---------------------------------------------------------------- 日志 */
function appendLog(text, kind) {
  const box = $('logBox');
  const empty = box.querySelector('.log-empty');
  if (empty) empty.remove();
  const now = new Date();
  const stamp = [now.getHours(), now.getMinutes(), now.getSeconds()]
    .map((n) => String(n).padStart(2, '0')).join(':');
  const line = document.createElement('div');
  line.className = 'log-line' + (kind ? ' ' + kind : '');
  line.innerHTML = '<span class="log-time"></span><span class="log-text"></span>';
  line.querySelector('.log-time').textContent = `[${stamp}]`;
  line.querySelector('.log-text').textContent = text;
  const atBottom = box.scrollHeight - box.scrollTop - box.clientHeight < 40;
  box.appendChild(line);
  while (box.childElementCount > 300) box.removeChild(box.firstChild);
  if (atBottom) box.scrollTop = box.scrollHeight;
}

/* ---------------------------------------------------------------- 页面切换 */
const PAGE_META = {
  home: { title: '首页', sub: '欢迎回来', crumb: '工作台 / 首页' },
  search: { title: '搜索视频', sub: '站内搜索 · 封面浏览 · 选中即下载', crumb: '工作台 / 搜索视频' },
  detail: { title: '视频详情', sub: '选择分 P 与清晰度', crumb: '工作台 / 搜索视频 / 详情' },
  link: { title: '链接下载', sub: '粘贴 BV 号 / av 号 / 短链', crumb: '工作台 / 链接下载' },
  login: { title: '扫码登录', sub: '官方二维码 · 解锁高清', crumb: '工作台 / 扫码登录' },
  settings: { title: '设置', sub: '账号、目录与偏好', crumb: '工作台 / 设置' },
};

/* 无边框窗口的拖动：WebView2 的渲染窗口在别的线程，宿主的 WM_NCHITTEST 轮不到，
   所以由页面在 .drag 区域内 mousedown 时通知宿主，宿主趁机进入系统的移动循环。
   .no-drag（窗口按钮、状态胶囊等）里按下不拖，留给页面自己处理。 */
const NO_DRAG = '.no-drag,button,input,textarea,select,a,.win-btn,.nav-item';
const EDGE = 5;

/* 光标所在的位置属于哪条边框（不在边缘返回空串） */
function edgeZoneOf(x, y) {
  const w = window.innerWidth;
  const h = window.innerHeight;
  const l = x <= EDGE, r = x >= w - EDGE, t = y <= EDGE, b = y >= h - EDGE;
  if (t && l) return 'topleft';
  if (t && r) return 'topright';
  if (b && l) return 'bottomleft';
  if (b && r) return 'bottomright';
  if (l) return 'left';
  if (r) return 'right';
  if (t) return 'top';
  if (b) return 'bottom';
  return '';
}

function bindWindowGestures() {
  $$('.drag').forEach((zone) => {
    zone.addEventListener('mousedown', (ev) => {
      if (ev.button !== 0) return;
      if (ev.target.closest(NO_DRAG)) return;
      if (edgeZoneOf(ev.clientX, ev.clientY)) return;   // 贴边的那几像素优先当缩放
      post({ cmd: 'window.dragStart' });
      ev.preventDefault();
    });
    zone.addEventListener('dblclick', (ev) => {
      if (ev.target.closest(NO_DRAG)) return;
      post({ cmd: 'window.max' });
      ev.preventDefault();
    });
  });

  // 边缘缩放：WebView 盖满客户区，页面自己知道窗口边界，按位置进入系统缩放循环
  const CURSOR = {
    topleft: 'nwse-resize', bottomright: 'nwse-resize',
    topright: 'nesw-resize', bottomleft: 'nesw-resize',
    left: 'ew-resize', right: 'ew-resize', top: 'ns-resize', bottom: 'ns-resize',
  };
  let current = '';
  document.addEventListener('mousemove', (ev) => {
    if (ev.buttons) return;               // 拖动中不改光标，交给系统
    const zone = edgeZoneOf(ev.clientX, ev.clientY);
    if (zone === current) return;
    current = zone;
    document.documentElement.style.cursor = zone ? CURSOR[zone] : '';
  });
  document.addEventListener('mousedown', (ev) => {
    if (ev.button !== 0) return;
    const zone = edgeZoneOf(ev.clientX, ev.clientY);
    if (!zone) return;
    post({ cmd: 'window.resizeStart', edge: zone });
    ev.preventDefault();
  });
}

function gotoPage(page) {
  if (page === 'detail' && state.page !== 'detail') state.prevPage = state.page;
  state.page = page;
  $$('.page').forEach((el) => el.classList.toggle('is-active', el.id === 'page-' + page));
  $$('.nav-item').forEach((el) => {
    const target = page === 'detail' ? state.origin : page;
    el.classList.toggle('is-active', el.dataset.page === target);
  });
  const meta = PAGE_META[page] || PAGE_META.home;
  $('pageTitle').textContent = meta.title;
  $('pageSub').textContent = meta.sub;
  $('crumbs').textContent = meta.crumb;
  $('scroller').scrollTop = 0;

  if (page === 'login' && !state.qrRequested) {
    state.qrRequested = true;
    requestQr();
  }
  if (page === 'link') {
    $('urlInput').focus();
    if (prefs.clipboard) fillFromClipboard();
  }
  if (page === 'search') {
    const input = $('searchInput');
    if (!input.value) input.focus();
  }
  // 顶栏文案长度会随页面变化，重新量一次拖动区
}

$$('.nav-item').forEach((el) => el.addEventListener('click', () => gotoPage(el.dataset.page)));
$$('[data-goto]').forEach((el) => el.addEventListener('click', () => gotoPage(el.dataset.goto)));

$('backBtn').addEventListener('click', () => gotoPage(state.prevPage || 'search'));

/* ---------------------------------------------------------------- 窗口按钮 */
$$('.win-btn').forEach((el) => {
  el.addEventListener('click', () => post({ cmd: 'window.' + el.dataset.win }));
});

/* ---------------------------------------------------------------- 账号 */
function applyAuth(logged, cookie) {
  state.logged = !!logged;
  if (cookie !== undefined) state.cookie = cookie || '';
  const card = $('accountCard');
  card.classList.toggle('is-logged', state.logged);
  const avatar = $('avatar');
  avatar.innerHTML = '<span>B</span>';
  $('accountName').textContent = state.logged ? '已登录' : '未登录';
  $('accountHint').textContent = state.logged ? '高清清晰度已解锁' : '扫码登录解锁高清';
  $('loginState').textContent = state.logged ? '已登录' : '未登录';
  $('loginQuality').textContent = state.logged ? '跟随账号权限（会员可 4K）' : '480P（未登录）';
  $('loginCookie').textContent = state.cookie ? maskCookie(state.cookie) : '—';
  $('envAccount').textContent = state.logged ? '已登录' : '未登录（最高 480P）';
  $('envAccount').className = state.logged ? 'ok' : 'warn';
  if (document.activeElement !== $('cookieInput')) $('cookieInput').value = state.cookie;
}

function maskCookie(cookie) {
  if (!cookie) return '—';
  const match = /SESSDATA=([^;]+)/.exec(cookie);
  const value = match ? match[1] : cookie;
  if (value.length <= 12) return value;
  return value.slice(0, 6) + '…' + value.slice(-4);
}

$('accountCard').addEventListener('click', () => gotoPage('login'));

/* ---------------------------------------------------------------- 搜索 */
function renderSkeleton() {
  const list = $('resultList');
  list.innerHTML = '';
  for (let i = 0; i < 8; i += 1) {
    const box = document.createElement('div');
    box.className = 'skeleton';
    box.innerHTML = '<div class="sk-cover"></div><div class="sk-line"></div><div class="sk-line short"></div>';
    list.appendChild(box);
  }
}

function renderEmpty(title, desc) {
  $('resultList').innerHTML = `
    <div class="empty">
      <svg viewBox="0 0 24 24" fill="none"><circle cx="10.5" cy="10.5" r="6.5" stroke="currentColor" stroke-width="1.6"/><path d="m15.5 15.5 5 5" stroke="currentColor" stroke-width="1.6" stroke-linecap="round"/></svg>
      <b>${title}</b><span>${desc}</span>
    </div>`;
}

function buildCard(item) {
  const card = document.createElement('article');
  card.className = 'vcard';
    card.innerHTML = `
      <div class="vcard-cover">
        <img alt="" loading="lazy">
        <span class="vcard-time"></span>
        <span class="vcard-play"><svg viewBox="0 0 16 16" fill="none"><path d="M5.5 3.6 12 8l-6.5 4.4z" fill="currentColor"/></svg></span>
      </div>
      <div class="vcard-body">
        <div class="vcard-title"></div>
        <div class="vcard-meta">
          <span class="up"></span>
          <span class="sep">·</span>
          <span class="play"></span>
        </div>
      </div>`;
    const img = card.querySelector('img');
    coverOf(item.cover, img);
    card.querySelector('.vcard-time').textContent = item.duration || '';
    card.querySelector('.vcard-title').textContent = item.title;
    card.querySelector('.up').textContent = item.author || '未知 UP 主';
    card.querySelector('.play').textContent = cn(item.play) + ' 播放';
    card.title = item.title;
    const open = () => openVideo('https://www.bilibili.com/video/' + item.bvid, 'search');
    card.addEventListener('click', open);
  return card;
}

function appendResults(items) {
  const list = $('resultList');
  const frag = document.createDocumentFragment();
  items.forEach((item) => frag.appendChild(buildCard(item)));
  list.appendChild(frag);
}

function renderResults(items, page, totalPages) {
  const list = $('resultList');
  list.innerHTML = '';
  if (!items.length) {
    renderEmpty('没有找到结果', '换个关键词，或翻到其他页看看');
    return;
  }
  appendResults(items);
  // 预取第一张封面，减少首屏空白
  if (items[0] && items[0].cover) new Image().src = items[0].cover;
  state.pageNo = page;
  state.totalPages = Math.max(1, totalPages || 1);
}

function renderPager(page, totalPages) {
  state.pageNo = page;
  state.totalPages = Math.max(1, totalPages || 1);
  $('prevPage').disabled = page <= 1;
  $('nextPage').disabled = page >= state.totalPages;
  $('searchMeta').textContent =
    `第 ${page} / ${state.totalPages} 页 · 已加载 ${state.items.length} 条 · 关键词「${state.keyword}」`;

  const tip = $('loadTip');
  if (tip) {
    const atEnd = page >= state.totalPages;
    tip.classList.toggle('is-end', atEnd);
    tip.textContent = atEnd
      ? '已经到底了 · B 站搜索每页固定 20 条，最多返回 50 页'
      : (state.loadingMore ? '正在加载下一页…' : '继续向下滚动，自动加载下一页');
  }

  const chips = $('pageChips');
  chips.innerHTML = '';
  const size = 5;
  let start = Math.max(1, page - Math.floor(size / 2));
  let end = Math.min(state.totalPages, start + size - 1);
  start = Math.max(1, end - size + 1);

  const add = (p) => {
    const btn = document.createElement('button');
    btn.className = 'page-chip' + (p === page ? ' is-active' : '');
    btn.textContent = String(p);
    btn.addEventListener('click', () => doSearch(p));
    chips.appendChild(btn);
  };
  const sep = () => {
    const s = document.createElement('span');
    s.className = 'page-chip sep';
    s.textContent = '…';
    chips.appendChild(s);
  };

  if (start > 1) { add(1); if (start > 2) sep(); }
  for (let i = start; i <= end; i += 1) add(i);
  if (end < state.totalPages) {
    if (end < state.totalPages - 1) sep();
    add(state.totalPages);
  }
}

function doSearch(page, opts) {
  const keyword = $('searchInput').value.trim();
  if (!keyword) {
    toast('请输入搜索关键词');
    $('searchInput').focus();
    return;
  }
  const append = !!(opts && opts.append) && state.keyword === keyword;
  state.keyword = keyword;
  state.appendMode = append;
  state.loadingMore = append;
  if (append) {
    // 追加模式：保留已有结果，只在底部转圈，避免整屏闪一下
    $('searchMeta').textContent = `正在加载第 ${page} 页…`;
    if ($('loadTip')) {
      $('loadTip').classList.remove('is-end');
      $('loadTip').textContent = '正在加载下一页…';
    }
    setStatus('加载更多…', 'busy');
  } else {
    $('searchBtn').disabled = true;
    $('searchMeta').textContent = '正在向 B 站查询…';
    $('pager').style.display = 'none';
    if ($('loadTip')) $('loadTip').textContent = '';
    renderSkeleton();
    setStatus('搜索中…', 'busy');
  }
  post({ cmd: 'search', keyword, page: page || 1 });
}

$('searchBtn').addEventListener('click', () => doSearch(1));
$('searchInput').addEventListener('keydown', (ev) => { if (ev.key === 'Enter') doSearch(1); });
$('searchInput').addEventListener('input', () => {
  $('searchClear').classList.toggle('is-on', !!$('searchInput').value);
});
$('searchClear').addEventListener('click', () => {
  $('searchInput').value = '';
  $('searchClear').classList.remove('is-on');
  $('searchInput').focus();
});
$('searchReload').addEventListener('click', () => doSearch(1));
$('prevPage').addEventListener('click', () => doSearch(state.pageNo - 1));
$('nextPage').addEventListener('click', () => doSearch(state.pageNo + 1, { append: true }));

// 滚到接近底部就自动续拉下一页（B 站每页固定 20 条，靠翻页累加）
$('scroller').addEventListener('scroll', () => {
  if (state.page !== 'search' || state.loadingMore || !state.keyword) return;
  if (state.pageNo >= state.totalPages) return;
  const sc = $('scroller');
  if (sc.scrollTop <= 0) return;               // 空结果时不要连翻 50 页
  if (sc.scrollHeight - sc.scrollTop - sc.clientHeight < 320) {
    doSearch(state.pageNo + 1, { append: true });
  }
});

/* ---------------------------------------------------------------- 详情 */
function openVideo(input, origin) {
  state.origin = origin || 'search';
  state.video = null;
  state.pageIndex = 0;
  $('detailTitle').textContent = '正在解析…';
  $('detailOwner').textContent = '—';
  $('detailStats').innerHTML = '<div><b>—</b><span>播放</span></div><div><b>—</b><span>弹幕</span></div><div><b>—</b><span>点赞</span></div><div><b>—</b><span>投币</span></div><div><b>—</b><span>收藏</span></div>';
  $('pageList').innerHTML = '';
  $('qualityChips').innerHTML = '';
  $('qualityHint').textContent = '解析后自动获取';
  $('progressFile').textContent = '—';
  gotoPage('detail');
  setStatus('解析中…', 'busy');
  post({ cmd: 'parse', input });
}

function renderDetail(payload) {
  state.video = payload;
  state.pageIndex = 0;
  state.qualities = [];

  $('detailTitle').textContent = payload.title || '未命名视频';
  $('detailOwner').textContent = payload.owner || '未知 UP 主';
  $('detailOwnerInitial').textContent = (payload.owner || 'U').slice(0, 1);
  const face = $('detailOwnerFace');
  if (payload.ownerFace) {
    face.style.display = 'block';
    face.src = payload.ownerFace;
    face.onerror = () => { face.style.display = 'none'; };
  } else {
    face.style.display = 'none';
    face.removeAttribute('src');
  }
  $('detailDate').textContent = dateText(payload.pubdate);
  $('detailDuration').textContent = payload.duration || '--:--';
  $('detailDesc').textContent = payload.desc || '这个视频没有简介。';
  $('detailBvid').textContent = `${payload.bvid}${payload.aid ? ' · av' + payload.aid : ''}`;
  coverOf(payload.cover, $('detailCoverImg'), document.querySelector('.cover-fallback'));

  const stats = [
    ['播放', cn(payload.view)],
    ['弹幕', cn(payload.danmaku)],
    ['点赞', cn(payload.like)],
    ['投币', cn(payload.coin)],
    ['收藏', cn(payload.favorite)],
  ];
  $('detailStats').innerHTML = stats
    .map(([k, v]) => `<div><b>${v}</b><span>${k}</span></div>`).join('');

  renderPages(payload.pages || []);
  post({ cmd: 'qualities', cid: (payload.pages[0] || {}).cid || '' });
  setStatus('解析完成', 'ok');
}

function renderPages(pages) {
  const box = $('pageList');
  box.innerHTML = '';
  $('pagesBlock').style.display = pages.length ? 'block' : 'none';
  box.classList.toggle('single', pages.length <= 1);
  pages.forEach((pg, index) => {
    const btn = document.createElement('button');
    btn.className = 'page-item' + (index === 0 ? ' is-active' : '');
    btn.innerHTML = `<span class="pi-no">P${pg.index}</span><span class="pi-name"></span><span class="pi-time"></span>`;
    btn.querySelector('.pi-name').textContent = pages.length > 1 ? (pg.part || '未命名分P') : '完整视频';
    btn.querySelector('.pi-time').textContent = pg.duration;
    btn.addEventListener('click', () => {
      state.pageIndex = index;
      $$('#pageList .page-item').forEach((el) => el.classList.toggle('is-active', el === btn));
      $('qualityChips').innerHTML = '';
      $('qualityHint').textContent = '正在获取可用清晰度…';
      post({ cmd: 'qualities', cid: pg.cid });
    });
    box.appendChild(btn);
  });
}

function renderQualities(payload) {
  const list = (payload.list || []).filter((q) => q.qn !== 127);
  state.qualities = list;
  const chips = $('qualityChips');
  chips.innerHTML = '';

  const addChip = (qn, label, sub, enabled) => {
    const btn = document.createElement('button');
    btn.className = 'chip' + (qn === state.qn ? ' is-active' : '');
    btn.disabled = !enabled;
    btn.innerHTML = `<span></span><small></small>`;
    btn.firstChild.textContent = label;
    btn.lastChild.textContent = sub || '';
    btn.addEventListener('click', () => {
      state.qn = qn;
      $$('#qualityChips .chip').forEach((el) => el.classList.toggle('is-active', el === btn));
    });
    chips.appendChild(btn);
  };

  const anyAvailable = list.some((q) => q.available);
  if (!anyAvailable) {
    // 接口没给出可用列表时给出兜底项，由内核按账号权限自动降级
    addChip(127, '自动', '最高', true);
    addChip(80, '1080P', '', true);
    addChip(64, '720P', '', true);
    addChip(32, '480P', '', true);
    $('qualityHint').textContent = '按账号权限自动匹配';
    return;
  }

  const QN_NAME = {
    127: '8K', 126: '杜比视界', 125: 'HDR', 120: '4K', 116: '1080P60',
    112: '1080P+', 80: '1080P', 74: '720P60', 64: '720P', 32: '480P', 16: '360P',
  };
  const nameOf = (q) => QN_NAME[q.qn] || q.label.replace(/^(高清|清晰|流畅|超清)\s*/, '');

  addChip(127, '自动', '最高', true);
  list.forEach((q) => addChip(q.qn, nameOf(q), '', q.available));
  const best = list.find((q) => q.available);
  $('qualityHint').textContent = best
    ? `当前最高可用 ${nameOf(best)}`
    : '当前账号无可用清晰度';
}

/* 清晰度 / 模式 / 目录 */
$$('#modeSeg .seg-item').forEach((btn) => {
  btn.addEventListener('click', () => {
    state.mode = btn.dataset.mode;
    $$('#modeSeg .seg-item').forEach((b) => b.classList.toggle('is-active', b === btn));
  });
});
$$('#prefMode .seg-item').forEach((btn) => {
  btn.addEventListener('click', () => {
    prefs.mode = btn.dataset.mode;
    savePrefs();
    $$('#prefMode .seg-item').forEach((b) => b.classList.toggle('is-active', b === btn));
  });
});

$('browseBtn').addEventListener('click', () => post({ cmd: 'settings.browse' }));
$('openDirBtn').addEventListener('click', () => post({ cmd: 'shell.openFolder', path: $('dirInput').value }));
$('openFolderBtn').addEventListener('click', () => post({ cmd: 'shell.openFolder', path: $('dirInput').value }));
$('openOriginal').addEventListener('click', () => {
  if (!state.video) { toast('请先解析视频'); return; }
  post({ cmd: 'shell.openUrl', url: 'https://www.bilibili.com/video/' + state.video.bvid });
});

$('openFileBtn').addEventListener('click', () => {
  if (state.lastFile) post({ cmd: 'shell.openPath', path: state.lastFile });
});

$('startBtn').addEventListener('click', () => {
  if (state.downloading) return;
  if (!state.video) { toast('请先解析视频'); return; }
  state.downloading = true;
  $('startBtn').disabled = true;
  $('stopBtn').disabled = false;
  $('progressFile').textContent = '下载中…';
  $('openFileBtn').disabled = true;
  post({
    cmd: 'download',
    pageIndex: state.pageIndex,
    qn: state.qn,
    mode: state.mode,
    dir: $('dirInput').value,
  });
});

$('stopBtn').addEventListener('click', () => {
  $('stopBtn').disabled = true;
  post({ cmd: 'stop' });
  setStatus('正在停止…', 'busy');
});

/* ---------------------------------------------------------------- 链接页 */
$('parseBtn').addEventListener('click', () => {
  const input = $('urlInput').value.trim();
  const box = $('parseState');
  if (!input) {
    box.className = 'parse-state is-err';
    box.textContent = '请先粘贴视频链接或 BV 号';
    $('urlInput').focus();
    return;
  }
  box.className = 'parse-state';
  box.textContent = '正在解析：' + input;
  openVideo(input, 'link');
});
$('urlInput').addEventListener('keydown', (ev) => { if (ev.key === 'Enter') $('parseBtn').click(); });
$$('.sample').forEach((btn) => btn.addEventListener('click', () => {
  $('urlInput').value = 'https://www.bilibili.com/video/' + btn.dataset.bv;
  $('parseBtn').click();
}));

async function fillFromClipboard() {
  if (!navigator.clipboard || !navigator.clipboard.readText) return;
  try {
    const text = (await navigator.clipboard.readText()).trim();
    if (/BV[0-9A-Za-z]{10}|av\d+|b23\.tv|bilibili\.com\/video/.test(text)) {
      $('urlInput').value = text;
      $('parseState').className = 'parse-state is-ok';
      $('parseState').textContent = '已从剪贴板填入链接';
    }
  } catch (err) {
    /* 无剪贴板权限时忽略 */
  }
}

/* ---------------------------------------------------------------- 扫码登录 */
function requestQr() {
  $('qrFrame').classList.remove('has-code', 'is-done');
  $('qrSpinner').classList.add('is-on');
  $('qrPlaceholderText').textContent = '正在向 B 站申请二维码…';
  $('qrStatus').textContent = '获取中';
  $('qrStatus').className = 'qr-state is-busy';
  setStatus('获取二维码…', 'busy');
  post({ cmd: 'login.start' });
}
$('qrRefresh').addEventListener('click', requestQr);
$('loginClear').addEventListener('click', () => {
  post({ cmd: 'cookie.clear' });
  toast('已退出登录');
});

function decodeBase64(text) {
  const binary = atob(text);
  const bytesArr = new Uint8Array(binary.length);
  for (let i = 0; i < binary.length; i += 1) bytesArr[i] = binary.charCodeAt(i);
  return bytesArr;
}

function drawQr(payload) {
  const size = payload.size;
  const bits = decodeBase64(payload.bits);
  const canvas = $('qrCanvas');
  const cssSize = 212;
  const dpr = window.devicePixelRatio || 1;
  canvas.width = Math.round(cssSize * dpr);
  canvas.height = Math.round(cssSize * dpr);
  const ctx = canvas.getContext('2d');
  ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
  ctx.fillStyle = '#ffffff';
  ctx.fillRect(0, 0, cssSize, cssSize);
  ctx.fillStyle = '#1b2330';
  const cell = cssSize / size;
  for (let y = 0; y < size; y += 1) {
    for (let x = 0; x < size; x += 1) {
      const index = y * size + x;
      if (bits[index >> 3] & (0x80 >> (index & 7))) {
        ctx.fillRect(Math.floor(x * cell), Math.floor(y * cell), Math.ceil(cell), Math.ceil(cell));
      }
    }
  }
  $('qrFrame').classList.add('has-code');
  $('qrFrame').classList.remove('is-done');
  $('qrSpinner').classList.remove('is-on');
  $('qrStatus').textContent = '请用手机扫码';
  $('qrStatus').className = 'qr-state is-busy';
  setStatus('等待扫码', 'busy');
}

function onQrState(payload) {
  const map = {
    loading: ['获取中', 'qr-state is-busy', '获取二维码…', 'busy'],
    waiting: ['等待扫码', 'qr-state is-busy', '等待扫码', 'busy'],
    scanned: ['已扫码，请在手机确认', 'qr-state is-busy', '已扫码', 'busy'],
    expired: ['二维码已过期，请刷新', 'qr-state is-err', '二维码已过期', 'err'],
    ok: ['登录成功', 'qr-state is-ok', '登录成功', 'ok'],
    error: ['获取失败', 'qr-state is-err', '获取二维码失败', 'err'],
  };
  const info = map[payload.state] || [payload.message || '', 'qr-state', '', ''];
  $('qrStatus').textContent = info[0];
  $('qrStatus').className = info[1];
  if (info[2]) setStatus(info[2], info[3]);
  if (payload.state === 'ok') {
    $('qrFrame').classList.add('is-done');
    $('qrFrame').classList.remove('has-code');
    toast('扫码登录成功');
  }
  if (payload.state === 'expired' || payload.state === 'error') {
    $('qrFrame').classList.remove('has-code');
    $('qrPlaceholderText').textContent = payload.message || '请点击下方按钮重新获取';
    $('qrSpinner').classList.remove('is-on');
  }
  if (payload.message) appendLog(payload.message, payload.state === 'ok' ? 'ok' : '');
}

/* ---------------------------------------------------------------- 设置 */
function loadPrefs() {
  try {
    const raw = localStorage.getItem(PREF_KEY);
    if (raw) Object.assign(prefs, JSON.parse(raw));
  } catch (err) { /* ignore */ }
  $$('#prefMode .seg-item').forEach((b) => b.classList.toggle('is-active', b.dataset.mode === prefs.mode));
  $('prefClipboard').checked = !!prefs.clipboard;
  state.mode = prefs.mode;
  $$('#modeSeg .seg-item').forEach((b) => b.classList.toggle('is-active', b.dataset.mode === prefs.mode));
}
function savePrefs() {
  try { localStorage.setItem(PREF_KEY, JSON.stringify(prefs)); } catch (err) { /* ignore */ }
}

$('prefClipboard').addEventListener('change', () => {
  prefs.clipboard = $('prefClipboard').checked;
  savePrefs();
});
$('saveSettings').addEventListener('click', () => {
  post({ cmd: 'settings.save', cookie: $('cookieInput').value.trim(), dir: $('settingsDir').value.trim() });
});
$('settingsBrowse').addEventListener('click', () => post({ cmd: 'settings.browse' }));
$('settingsOpen').addEventListener('click', () => post({ cmd: 'shell.openFolder', path: $('settingsDir').value }));
$('clearCookie').addEventListener('click', () => {
  post({ cmd: 'cookie.clear' });
  $('cookieInput').value = '';
  toast('已清除登录状态');
});
$('toggleCookie').addEventListener('click', () => {
  const input = $('cookieInput');
  const reveal = input.type === 'password';
  input.type = reveal ? 'text' : 'password';
  $('toggleCookie').textContent = reveal ? '隐藏' : '显示';
});

/* ---------------------------------------------------------------- 下载历史 */
function loadHistory() {
  try {
    const raw = localStorage.getItem(HISTORY_KEY);
    return raw ? JSON.parse(raw) : [];
  } catch (err) { return []; }
}
function saveHistory(list) {
  try { localStorage.setItem(HISTORY_KEY, JSON.stringify(list.slice(0, 12))); } catch (err) { /* ignore */ }
}
function renderHistory() {
  const list = loadHistory();
  const box = $('historyList');
  if (!list.length) {
    box.innerHTML = '<div class="history-empty">还没有下载记录，去搜索一个视频试试</div>';
    return;
  }
  box.innerHTML = '';
  list.forEach((item) => {
    const row = document.createElement('div');
    row.className = 'history-item';
    row.innerHTML = `
      <div class="history-cover"><img alt=""></div>
      <div class="history-main">
        <div class="history-title ellipsis"></div>
        <div class="history-file ellipsis mono"></div>
      </div>
      <div class="history-meta"></div>
      <button class="history-open">打开</button>`;
    coverOf(item.cover, row.querySelector('img'));
    row.querySelector('.history-title').textContent = item.title;
    row.querySelector('.history-file').textContent = baseName(item.file) || item.file;
    row.querySelector('.history-meta').textContent = item.time;
    row.querySelector('.history-open').addEventListener('click', () => {
      if (item.file) post({ cmd: 'shell.openPath', path: item.file });
    });
    box.appendChild(row);
  });
}

$('clearHistory').addEventListener('click', () => {
  saveHistory([]);
  renderHistory();
  toast('已清空下载记录');
});

/* ---------------------------------------------------------------- 内核事件 */
function handleEvent(payload) {
  if (!payload || !payload.ev) return;
  switch (payload.ev) {
    case 'boot': {
      state.dir = payload.directory || '';
      $('dirInput').value = state.dir;
      $('settingsDir').value = state.dir;
      $('envDir').textContent = state.dir || '—';
      $('envDir').title = state.dir || '';
      $('envEngine').textContent = payload.engine || 'WebView2 + DirectWrite';
      $('envFfmpeg').textContent = payload.ffmpeg ? '已检测到 ffmpeg' : '未找到（仅影响合流）';
      $('envFfmpeg').className = payload.ffmpeg ? 'ok' : 'warn';
      $('aboutVersion').textContent = payload.version || 'v2.1.0';
      applyAuth(payload.logged, payload.cookie);
      setStatus('就绪');
      break;
    }
    case 'log':
      appendLog(payload.text);
      break;

    case 'search.start':
      break;
    case 'search.ok': {
      const page = payload.page || 1;
      const totalPages = payload.totalPages || 1;
      const incoming = payload.items || [];
      const append = state.appendMode && page > 1 && state.items.length > 0;
      state.loadingMore = false;
      state.items = append ? state.items.concat(incoming) : incoming;
      $('searchBtn').disabled = false;
      $('pager').style.display = 'flex';
      if (append) {
        appendResults(incoming);
        state.pageNo = page;
        state.totalPages = Math.max(1, totalPages);
        renderPager(page, totalPages);
      } else {
        renderResults(state.items, page, totalPages);
        renderPager(page, totalPages);
      }
      setStatus(`已加载 ${state.items.length} 条`, state.items.length ? 'ok' : '');
      if (!incoming.length) {
        if (append) toast('这一页没有更多结果了');
        else toast('没有搜到结果，换个关键词试试');
      }
      break;
    }
    case 'search.err':
      state.loadingMore = false;
      $('searchBtn').disabled = false;
      if (state.appendMode && state.items.length) {
        // 追加失败不要把已有结果清掉
        toast(payload.message || '加载下一页失败');
        setStatus('加载更多失败', 'err');
        if ($('loadTip')) $('loadTip').textContent = '加载失败，稍后再滚动试一次';
        break;
      }
      $('pager').style.display = 'flex';
      renderEmpty('搜索失败', payload.message || '请稍后重试');
      $('searchMeta').textContent = payload.message || '搜索失败';
      setStatus('搜索失败', 'err');
      appendLog(payload.message || '搜索失败', 'err');
      break;

    case 'parse.start':
      $('parseBtn').disabled = true;
      break;
    case 'parse.ok':
      $('parseBtn').disabled = false;
      $('parseState').className = 'parse-state is-ok';
      $('parseState').textContent = '解析完成，正在打开下载页…';
      renderDetail(payload);
      break;
    case 'parse.err':
      $('parseBtn').disabled = false;
      $('detailTitle').textContent = '解析失败';
      $('detailDesc').textContent = payload.message || '请检查链接是否正确';
      $('parseState').className = 'parse-state is-err';
      $('parseState').textContent = payload.message || '解析失败';
      setStatus('解析失败', 'err');
      appendLog(payload.message || '解析失败', 'err');
      toast(payload.message || '解析失败');
      break;

    case 'quality.start':
      $('qualityHint').textContent = '正在获取可用清晰度…';
      break;
    case 'quality.ok':
      if (state.video && (state.video.pages[state.pageIndex] || {}).cid !== payload.cid) break;
      renderQualities(payload);
      break;
    case 'quality.err':
      $('qualityHint').textContent = payload.message || '清晰度获取失败';
      break;

    case 'download.start':
      state.downloading = true;
      $('startBtn').disabled = true;
      $('stopBtn').disabled = false;
      $('progressStage').textContent = '下载中';
      $('progressPercent').textContent = '0';
      $('progressFill').style.width = '0%';
      setStatus('下载中…', 'busy');
      break;
    case 'progress': {
      const percent = Math.max(0, Math.min(100, payload.percent || 0));
      $('progressPercent').textContent = String(percent);
      $('progressFill').style.width = percent + '%';
      $('progressDone').textContent = payload.done
        ? bytes(payload.done) + (payload.total ? ' / ' + bytes(payload.total) : '')
        : '—';
      $('progressSpeed').textContent = payload.speed ? bytes(payload.speed) + '/s' : '—';
      $('progressStage').textContent = percent >= 100 ? '合流中' : '下载中';
      if (percent >= 100) setStatus('正在合流…', 'busy');
      break;
    }
    case 'download.done': {
      state.downloading = false;
      $('startBtn').disabled = false;
      $('stopBtn').disabled = true;
      $('progressStage').textContent = payload.ok ? '已完成' : '已中断';
      if (payload.ok) {
        $('progressPercent').textContent = '100';
        $('progressFill').style.width = '100%';
        $('progressSpeed').textContent = '—';
        state.lastFile = payload.file || '';
        $('progressFile').textContent = baseName(payload.file) || '—';
        $('progressFile').title = payload.file || '';
        $('openFileBtn').disabled = !payload.file;
        const list = loadHistory();
        list.unshift({
          title: state.video ? state.video.title : (payload.file || ''),
          cover: state.video ? state.video.cover : '',
          file: payload.file || '',
          mode: payload.mode || state.mode,
          time: new Date().toLocaleString('zh-CN', { hour12: false }).slice(0, 16),
        });
        saveHistory(list);
        renderHistory();
      }
      setStatus(payload.message || '', payload.ok ? 'ok' : 'err');
      appendLog(payload.message || '', payload.ok ? 'ok' : 'err');
      if (payload.ok) toast('下载完成：' + baseName(payload.file));
      break;
    }
    case 'download.err':
      state.downloading = false;
      $('startBtn').disabled = false;
      $('stopBtn').disabled = true;
      $('progressStage').textContent = '失败';
      setStatus('下载失败', 'err');
      appendLog(payload.message || '', 'err');
      toast(payload.message || '下载失败');
      break;
    case 'stopping':
      $('progressStage').textContent = '正在停止…';
      break;

    case 'qr.show':
      drawQr(payload);
      break;
    case 'qr.state':
      onQrState(payload);
      break;
    case 'auth':
      applyAuth(payload.logged, payload.cookie);
      break;

    case 'settings.saved':
      applyAuth(payload.logged, payload.cookie);
      if (payload.directory) {
        state.dir = payload.directory;
        $('dirInput').value = payload.directory;
        $('settingsDir').value = payload.directory;
        $('envDir').textContent = payload.directory;
        $('envDir').title = payload.directory;
      }
      toast('设置已保存');
      break;
    case 'settings.dir':
      state.dir = payload.directory;
      $('dirInput').value = payload.directory;
      $('settingsDir').value = payload.directory;
      $('envDir').textContent = payload.directory;
      $('envDir').title = payload.directory;
      break;
    default:
      break;
  }
}

if (bridge) bridge.addEventListener('message', (event) => handleEvent(event.data));

/* ---------------------------------------------------------------- 启动 */
window.addEventListener('DOMContentLoaded', () => {
  loadPrefs();
  renderHistory();
  $('logBox').innerHTML = '<div class="log-empty">等待任务…</div>';
  post({ cmd: 'app.ready' });

  const hash = (location.hash || '').replace('#', '');
  if (hash && PAGE_META[hash]) gotoPage(hash);
  $('searchInput').focus();

  // 首帧布局可能还没稳定，连报两次；之后随窗口尺寸变化重报
  bindWindowGestures();
});

window.addEventListener('keydown', (ev) => {
  if (ev.key === 'F5') {
    ev.preventDefault();
    post({ cmd: 'app.ready' });
  }
  if (ev.key === 'Escape' && state.page === 'detail') {
    gotoPage(state.prevPage || 'search');
  }
});

/* 拖拽标题栏时不选中文字，输入框保留可选 */
document.addEventListener('mousedown', (ev) => {
  if (ev.target.closest('.drag') && !ev.target.closest('input')) ev.preventDefault();
});
