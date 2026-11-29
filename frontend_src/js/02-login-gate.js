// ===== 登录门禁 =====
var AIMS_LOCKED_PAGES = ['dev', 'comm', 'alarm', 'data', 'danal', 'ai', 'know', 'tpl', 'maint', 'asset', 'lab', 'calib', 'ext', 'sys'];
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
    if (logged && aimsMustChangePassword()) open = !!(m && m[1] === 'password');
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
function aimsKickIfLocked() {
  var ap = document.querySelector('.page.active');
  if (!ap) return;
  var pid = ap.id.replace(/^page-/, '');
  if (pid !== 'sys' && aimsPageLocked(pid)) { aimsShowPageLock(pid); }
}
document.addEventListener('DOMContentLoaded', aimsRefreshLocks);
window.addEventListener('storage', function(e) {
  if (e.key === 'aims_token' || e.key === 'aims_refresh') {
    if (!aimsTokens().access) { aimsSessionExpired(t('signedOutOtherTab'), true); }
    else { aimsScheduleRefresh(); aimsRenderSession(); }
  }
});
document.addEventListener('DOMContentLoaded', function() {
  if (aimsTokens().access) {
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
  var timer = controller ? setTimeout(function(){ controller.abort(); }, options.timeout || 15000) : null;
  var opts = Object.assign({}, options);
  delete opts._retried;
  if (controller) opts.signal = controller.signal;
  opts.headers = Object.assign({'Content-Type': 'application/json'}, options.headers || {});
  var token = aimsTokens().access;
  var hadToken = !!token;
  if (token) opts.headers['Authorization'] = 'Bearer ' + token;
  return fetch(url, opts).then(function(resp) {
    if (timer) clearTimeout(timer);
    if (resp.status === 401 && !retried && aimsTokens().refresh && path.indexOf('/auth/') !== 0) {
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
        err.message = t('forcePwdRequired');
        aimsSetMustChangePassword(true);
        aimsShowForcePwd();
        aimsRenderSession();
        aimsGoToChangePassword();
      }
      if (resp.status === 401 && path.indexOf('/auth/') !== 0) {
        if (hadToken || retried) {
          aimsSessionExpired(aimsExpiredMsg());
          err.message = aimsExpiredMsg();
        } else {
          err.message = aimsExpiredMsg();
        }
      }
      throw err;
    });
    // P0: Handle 204 No Content / empty body cleanly instead of throwing JSON SyntaxError.
    if (resp.status === 204) return null;
    return resp.text().then(function(txt) {
      if (!txt) return null;
      return JSON.parse(txt);
    });
  }).catch(function(err) {
    if (timer) clearTimeout(timer);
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

// P0: Authenticated blob download (with 401 refresh retry) instead of unauthenticated window.open().
function downloadTemplate(path, _retried) {
  var url = apiBase() + path;
  var token = aimsTokens().access;
  var opts = { method: 'GET', headers: {} };
  if (token) opts.headers['Authorization'] = 'Bearer ' + token;
  return fetch(url, opts).then(function(resp) {
    if (resp.status === 401 && !_retried && aimsTokens().refresh) {
      return aimsRefresh(token).then(function() {
        aimsScheduleRefresh();
        return downloadTemplate(path, true);
      });
    }
    if (!resp.ok) {
      if (resp.status === 401 && token) aimsSessionExpired(aimsExpiredMsg());
      throw new Error('HTTP ' + resp.status);
    }
    var disp = resp.headers.get('Content-Disposition') || '';
    var m = /filename\*=UTF-8''([^;]+)|filename="?([^";]+)"?/i.exec(disp);
    var fname = m ? decodeURIComponent(m[1] || m[2]) : 'template.xlsx';
    return resp.blob().then(function(blob) {
      var a = document.createElement('a');
      var objUrl = URL.createObjectURL(blob);
      a.href = objUrl;
      a.download = fname;
      document.body.appendChild(a);
      a.click();
      document.body.removeChild(a);
      setTimeout(function() { URL.revokeObjectURL(objUrl); }, 1000);
    });
  }).catch(function(err) {
    alert((err && err.message) ? err.message : aimsExpiredMsg());
  });
}
