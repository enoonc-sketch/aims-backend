// ===== 登录门禁 =====
// 未登录时进不了这些页面：点击会跳到「系统设置 → 登录」，登录成功后自动回到原来想去的页面。
// 「系统设置」页本身承载登录表单，所以未登录时只开放“登录”这一个标签页，其余设置类标签页锁定。
// 数据分析（danal）也是高级功能（AI 解读、导入、图表），未登录同样锁定；
// 仪表盘 / 设备 / 通讯 / 告警 / 数据是基础浏览页，未登录时只显示演示数据，仍可看。
// 要增减受保护的页面只改这一个数组。
var AIMS_LOCKED_PAGES = ['dev', 'comm', 'alarm', 'data', 'danal', 'ai', 'know', 'tpl', 'maint', 'asset', 'lab', 'calib', 'ext', 'sys'];  // 1.0.14：fix-3 的门禁扩大（除仪表盘外全部页面）+ 1.0.13 的 calib
var AIMS_SYS_OPEN_TABS = ['login'];
var _aimsPendingPage = null;
var _aimsPendingTab = null;
function aimsLoggedIn() { return !!aimsTokens().access; }
function aimsPageLocked(id) { return AIMS_LOCKED_PAGES.indexOf(id) >= 0 && !aimsLoggedIn(); }
function aimsRefreshLocks() {
  var logged = aimsLoggedIn();
  if (typeof aimsEnforcePages === 'function') aimsEnforcePages();
  document.querySelectorAll('.nav-btn').forEach(function(b) {
    var m = /showPage\('(\w+)'/.exec(b.getAttribute('onclick') || '');
    b.classList.toggle('locked', !!(m && AIMS_LOCKED_PAGES.indexOf(m[1]) >= 0 && !logged));
  });
  var activeTabId = null;
  document.querySelectorAll('#page-sys .tab-btn').forEach(function(b) {
    var m = /switchSysTab\('(\w+)'/.exec(b.getAttribute('onclick') || '');
    var open = logged || (m && AIMS_SYS_OPEN_TABS.indexOf(m[1]) >= 0);
    if (logged && aimsMustChangePassword()) open = !!(m && m[1] === 'password');  // 默认口令未改：只开放“修改密码”
    b.style.display = open ? '' : 'none';
    if (b.classList.contains('active') && m) activeTabId = m[1];
  });
  if (!logged && activeTabId && AIMS_SYS_OPEN_TABS.indexOf(activeTabId) < 0) {
    var lb = document.querySelector('#page-sys .tab-btn[onclick*="\'login\'"]');
    if (lb && typeof switchSysTab === 'function') switchSysTab('login', lb);
  }
  var note = document.getElementById('pwForcedNote');
  if (note) note.style.display = aimsMustChangePassword() ? '' : 'none';
  if (logged && aimsMustChangePassword() && activeTabId && activeTabId !== 'password') {
    if (typeof aimsOpenChangePassword === 'function') aimsOpenChangePassword();
  }
}
function aimsShowLoginNeeded(id) {
  var name = ((translations[currentLang] || {})['pageTitle_' + id]) || id;
  var bar = document.getElementById('sessionBanner');
  if (bar) { bar.style.display = ''; bar.textContent = tf('loginNeeded', name); }
}
// 未登录打开受保护页面：不直接跳走，而是在该页面原地显示锁定屏——
// 页面内容本身不渲染，🔒 + 页面名 + “去登录”按钮都在本页，登录后自动回到这里。
// 这才是“直接锁定”：侧栏的 🔒 只是提示，进页面才真正锁住。
function aimsShowPageLock(id) {
  _aimsPendingPage = id;
  document.querySelectorAll('.page').forEach(function(p) { p.classList.remove('active'); });
  document.querySelectorAll('.nav-btn').forEach(function(b) { b.classList.remove('active'); });
  var nav = document.querySelector('.nav-btn[onclick*="\'' + id + '\'"]');
  if (nav) nav.classList.add('active');
  var name = ((translations[currentLang] || {})['pageTitle_' + id]) || id;
  var title = document.getElementById('aimsPageLockTitle');
  if (title) title.textContent = tf('pageLockTitle', name);
  var desc = document.getElementById('aimsPageLockDesc');
  if (desc) desc.textContent = t('pageLockDesc');
  var lock = document.getElementById('aimsPageLock');
  if (lock) lock.style.display = '';
  var pt = document.getElementById('pageTitle');
  if (pt) pt.textContent = name;
  aimsShowLoginNeeded(id);
}
function aimsHidePageLock() {
  var lock = document.getElementById('aimsPageLock');
  if (lock) lock.style.display = 'none';
}
function aimsAfterLogin() {
  aimsHidePageLock();
  var p = _aimsPendingPage; _aimsPendingPage = null;
  if (p && !aimsPageLocked(p)) showPage(p, document.querySelector('.nav-btn[onclick*="\'' + p + '\'"]'));
  var tb = _aimsPendingTab; _aimsPendingTab = null;
  if (tb && p === 'dev') aimsFocusDevice(tb);
  if (tb && p === 'sys') {
    var btn = document.querySelector('#page-sys .tab-btn[onclick*="\'' + tb + '\'"]');
    if (btn && typeof switchSysTab === 'function') switchSysTab(tb, btn);
  }
}
// 托盘“设置”用 #sys/settings 这样的 hash 直达指定页面/标签页。
// 未登录时先记下来去登录，登录成功后 aimsAfterLogin 再跳过去。
function aimsApplyDeepLink() {
  var h = (location.hash || '').replace(/^#/, '');
  if (!h) return;
  var parts = h.split('/');
  var page = parts[0], tab = parts[1] || null;
  var pages = ['dash', 'dev', 'comm', 'alarm', 'data', 'danal', 'ai', 'know', 'tpl', 'maint', 'asset', 'lab', 'calib', 'ext', 'sys'];
  if (pages.indexOf(page) < 0) return;
  if (!aimsLoggedIn()) {
    _aimsPendingPage = page;
    if ((page === 'sys' || page === 'dev') && tab) _aimsPendingTab = tab;
    if (page === 'sys') aimsGoToLogin();
    else aimsShowPageLock(page);
    return;
  }
  var nav = document.querySelector('.nav-btn[onclick*="\'' + page + '\'"]');
  if (nav) showPage(page, nav);
  if (page === 'sys' && tab) {
    var tb = document.querySelector('#page-sys .tab-btn[onclick*="\'' + tab + '\'"]');
    if (tb) switchSysTab(tab, tb);
  }
  if (page === 'dev' && tab) aimsFocusDevice(tab);
}
// 补丁 1.0.14-p1：托盘"最近报警"点开 #dev/<设备编号>：在设备页按编号筛选出这台设备。
// 设备列表可能还在加载，最多等 5 秒；编号只用于填搜索框（textContent 比较），不拼 HTML。
function aimsFocusDevice(code) {
  try { code = decodeURIComponent(code); } catch (e) {}
  var tries = 0;
  (function attempt() {
    var s = document.getElementById('devSearch');
    var ready = typeof devices !== 'undefined' && devices && devices.length;
    if (s && (ready || tries >= 25)) {
      s.value = code;
      if (typeof filterDevices === 'function') filterDevices();
      return;
    }
    if (tries++ < 25) setTimeout(attempt, 200);
  })();
}
function aimsKickIfLocked() {      // 会话失效/退出登录时，若正停在受保护页面，原地显示锁定屏
  var ap = document.querySelector('.page.active');
  if (!ap) return;
  var pid = ap.id.replace(/^page-/, '');
  if (pid !== 'sys' && aimsPageLocked(pid)) { aimsShowPageLock(pid); }
}
document.addEventListener('DOMContentLoaded', aimsRefreshLocks);
// Another tab logged in/out or rotated the refresh token: follow it.
window.addEventListener('storage', function(e) {
  if (e.key === 'aims_token' || e.key === 'aims_refresh') {
    if (!aimsTokens().access) { aimsSessionExpired(t('signedOutOtherTab'), true); }
    else { aimsScheduleRefresh(); aimsRenderSession(); }
  }
});
document.addEventListener('DOMContentLoaded', function() {
  if (aimsTokens().access) {
    // 1.0.14 修复：access token 已过期时先刷新再取 /auth/me。旧代码直接取
    // /auth/me，401 就 aimsSessionExpired() 清掉令牌——refresh token 明明还有
    // 7 天有效期，用户却被登出、还得用默认口令重新走一遍强制改密。
    var _boot = Promise.resolve();
    try {
      var _exp = aimsJwtExp(aimsTokens().access);
      if (_exp && _exp <= Date.now()) _boot = aimsRefresh().catch(function() {});
    } catch (e) {}
    _boot.then(function() {
      if (!aimsTokens().access) return;
      aimsScheduleRefresh();
      if (aimsMustChangePassword()) aimsGoToChangePassword();
      aimsFetch('/auth/me').then(function(me) {
        _aimsUser = me;
        if (me.must_change_password !== undefined) aimsSetMustChangePassword(!!me.must_change_password);
        if (me && me.must_change_password) aimsShowForcePwd();
        aimsRenderSession();
        if (aimsMustChangePassword()) aimsGoToChangePassword();
      })
        .catch(function(e) { if (e && e.httpStatus === 401) aimsSessionExpired(); });
    });
  }
  aimsRenderSession();
  aimsApplyDeepLink();
});

function aimsFetch(path, options) {
  options = options || {};
  var retried = !!options._retried;
  var url = apiBase() + path;
  var controller = (typeof AbortController !== 'undefined') ? new AbortController() : null;
  // 补丁 1.0.14-p1：默认超时 4 秒太短（首次查询、AI、慢磁盘时常被误报“无法连接”），改为 15 秒
  var timer = controller ? setTimeout(function(){ controller.abort(); }, options.timeout || 15000) : null;
  var opts = Object.assign({}, options);
  delete opts._retried;
  if (controller) opts.signal = controller.signal;
  opts.headers = Object.assign({'Content-Type': 'application/json'}, options.headers || {});
  var token = aimsTokens().access;
  var hadToken = !!token;   // 记住发请求时是否带过 Token：只有"登录过"的 401 才弹全局失效提示
  if (token) opts.headers['Authorization'] = 'Bearer ' + token;
  return fetch(url, opts).then(function(resp) {
    if (timer) clearTimeout(timer);
    if (resp.status === 401 && !retried && aimsTokens().refresh && path.indexOf('/auth/') !== 0) {
      // access token expired: rotate the refresh token once, then replay the request
      return aimsRefresh(token).then(function() {
        aimsScheduleRefresh();
        return aimsFetch(path, Object.assign({}, options, { _retried: true }));
      }, function(e) {
        if (!aimsTokens().access) aimsSessionExpired(aimsExpiredMsg());
        if (e && (e.httpStatus === 401 || e.httpStatus === 403)) e.message = aimsExpiredMsg();
        throw e;
      });
    }
    if (!resp.ok) return resp.json().catch(function(){return {};}).then(function(body){
      var err = new Error(aimsDetailText(body, resp.status));
      err.httpStatus = resp.status;
      var ra = parseInt(resp.headers.get('Retry-After'), 10);
      if (!isNaN(ra)) err.retryAfter = ra;
      if (resp.status === 403 && body && /PASSWORD_CHANGE_REQUIRED/i.test(String(body.detail || ''))) {
        // 服务端要求先改密码（比如页面启动时的自动取数先于 /auth/me）：补上标志并跳过去。
        // 1.0.14：detail 统一为小写 password_change_required（1.0.13 契约），这里大小写不敏感，
        // 以兼容 fix-3 的大写 PASSWORD_CHANGE_REQUIRED；同时弹出 fix-3 的改密码窗口。
        err.message = t('forcePwdRequired');
        aimsSetMustChangePassword(true);
        aimsShowForcePwd();
        aimsRenderSession();
        aimsGoToChangePassword();
      }
      if (resp.status === 401 && path.indexOf('/auth/') !== 0) {
        // 受保护接口返回 401：曾经登录过（带过 Token）→ 全局重新认证提示；
        // 匿名访问（从未登录）→ 保持页面内的静默提示，不弹"登录已失效"。
        if (hadToken || retried) {
          aimsSessionExpired(aimsExpiredMsg());
          err.message = aimsExpiredMsg();
        } else {
          err.message = aimsExpiredMsg();
        }
      }
      throw err;
    });
    return resp.json();
  }).catch(function(err) {
    if (timer) clearTimeout(timer);
    // 补丁 1.0.14-p1：网络层失败（没拿到任何 HTTP 响应）时的自愈：
    //  1) 用的是本机保存的端点且与页面地址不同 → 改用页面地址重试一次；
    //  2) GET 请求 → 等 800ms 再试一次（后端刚重启、网络瞬断）。写请求不自动重试，避免重复提交。
    var netErr = !err || (err.httpStatus == null && (err.name === 'TypeError' || err.name === 'AbortError'));
    if (netErr && !options._netRetried) {
      var saved = null;
      try { saved = localStorage.getItem('aims_api_endpoint'); } catch (e) {}
      var originBase = defaultApiBase();
      if (saved && !_aimsEndpointFallback && saved.replace(/\/$/, '') !== originBase) {
        _aimsEndpointFallback = true;
        try { console.warn('AIMS: saved API endpoint unreachable, falling back to', originBase); } catch (e) {}
        return aimsFetch(path, Object.assign({}, options, { _netRetried: true }));
      }
      var method = String(options.method || 'GET').toUpperCase();
      if (method === 'GET') {
        return new Promise(function(r) { setTimeout(r, 800); }).then(function() {
          return aimsFetch(path, Object.assign({}, options, { _netRetried: true }));
        });
      }
    }
    if (netErr && !(typeof navigator !== 'undefined' && navigator.onLine === false)) aimsShowNetBanner(true);
    throw err;
  }).then(function(v) { aimsShowNetBanner(false); return v; });
}

// 补丁 1.0.14-p1：连不上后端时页面顶部给一个明确的提示条（含当前地址与一键“恢复默认地址”），
// 连上后自动消失；浏览器重新联网时自动刷新数据。
function aimsShowNetBanner(on) {
  var b = document.getElementById('aimsNetBanner');
  if (!on) { if (b) b.style.display = 'none'; return; }
  if (!b) {
    b = document.createElement('div');
    b.id = 'aimsNetBanner';
    b.setAttribute('role', 'alert');
    b.style.cssText = 'position:fixed;top:0;left:0;right:0;z-index:9999;padding:8px 14px;background:#fff1f0;border-bottom:1px solid #ffa39e;color:#a8071a;font-size:13px';
    document.body.appendChild(b);
  }
  b.textContent = '';
  var msg = document.createElement('span');
  msg.textContent = t('netBannerMsg') + ' ' + apiBase() + ' ';
  b.appendChild(msg);
  var mk = function(label, fn) {
    var a = document.createElement('button');
    a.className = 'btn btn-gray'; a.style.cssText = 'padding:2px 10px;margin-left:6px';
    a.textContent = label; a.onclick = fn; b.appendChild(a);
  };
  mk(t('netBannerRetry'), function() { aimsShowNetBanner(false); if (typeof refreshData === 'function') refreshData(); });
  mk(t('netBannerReset'), function() {
    try { localStorage.removeItem('aims_api_endpoint'); } catch (e) {}
    _aimsEndpointFallback = false;
    var el = document.getElementById('apiEndpoint'); if (el) el.value = '';
    aimsShowNetBanner(false); if (typeof refreshData === 'function') refreshData();
  });
  b.style.display = '';
}
window.addEventListener('online', function() {
  aimsShowNetBanner(false);
  if (typeof refreshData === 'function') refreshData();
});
window.addEventListener('offline', function() { aimsShowNetBanner(true); });

// Triggers a browser download of a template file served by a GET endpoint
// with Content-Disposition: attachment — no blob handling needed, the
// browser does the right thing just by navigating to the URL.
function downloadTemplate(path) {
  window.open(apiBase() + path, '_blank');
}

