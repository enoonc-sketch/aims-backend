// ===== API Bridge: connect this HTML straight to the FastAPI + DB backend =====
// Falls back to local demo data whenever the backend is unreachable, so the page
// keeps working standalone (matches the offline / EXE mode).
// Same-origin by default (the UI is served by the backend at /ui, so https pages never
// call an http API = no mixed content, and no CORS is needed). file:// falls back to loopback.
document.addEventListener('DOMContentLoaded', function() {
  var el = document.getElementById('apiEndpoint');
  if (el && !el.value) el.value = defaultApiBase();
});
function defaultApiBase() {
  return (location.protocol === 'http:' || location.protocol === 'https:')
    ? location.origin + '/api/v1' : 'http://127.0.0.1:8000/api/v1';
}
// 补丁 1.0.14-p1：本机保存的 API 端点连不上时（换了端口/机器、旧配置残留），
// 自动改用页面所在地址，不再让整个界面一直“无法连接后端”。见 aimsFetch 的网络错误分支。
var _aimsEndpointFallback = false;
function apiBase() {
  try {
    var saved = localStorage.getItem('aims_api_endpoint');
    if (saved && !_aimsEndpointFallback) return saved.replace(/\/$/, '');
  } catch (e) {}
  var el = document.getElementById('apiEndpoint');
  var v = (el && el.value) ? el.value : defaultApiBase();
  return v.replace(/\/$/, '');
}

// ---- Session tokens: short-lived access token + rotating refresh token ----
// 登录失效时全站统一的提示文案（随界面语言切换）（登录接口自身 401 是"用户名或密码错误"，不走这条）
function aimsExpiredMsg() {
  try { return t('sessionExpired'); } catch (e) { return 'Your session has expired. Please sign in again (System → Login).'; }
}
function aimsTokens() {
  try { return { access: localStorage.getItem('aims_token'), refresh: localStorage.getItem('aims_refresh') }; }
  catch (e) { return { access: null, refresh: null }; }
}
function aimsStoreTokens(data) {
  try {
    localStorage.setItem('aims_token', data.access_token);
    if (data.refresh_token) localStorage.setItem('aims_refresh', data.refresh_token);
    // 登录 / 刷新 / 改密码都会返回 must_change_password：有这个字段就同步，
    // 没有就不动（老后端兼容）。
    if (data.must_change_password !== undefined) aimsSetMustChangePassword(!!data.must_change_password);
  } catch (e) {}
  aimsReportUiState();
}
function aimsClearTokens() {
  try { localStorage.removeItem('aims_token'); localStorage.removeItem('aims_refresh'); aimsSetMustChangePassword(false); } catch (e) {}
  // 1.0.14 修复：登出/会话过期也要藏起改密弹窗——旧代码只清令牌，z-index 10000
  // 全屏覆盖的 #forcePwdOverlay（没有关闭按钮）会一直盖住登录表单，只能手动刷新页面。
  aimsHideForcePwd();
  aimsReportUiState();
}
// ---- 强制改密码：账号仍用默认管理员口令时，改掉之前只能用“修改密码”这一个功能。
// 标志由后端在登录 / 刷新 / /auth/me 里给出，存在令牌旁边，刷新页面后也还在。
function aimsMustChangePassword() {
  try { return localStorage.getItem('aims_must_change_pw') === '1'; } catch (e) { return false; }
}
function aimsSetMustChangePassword(on) {
  try {
    if (on) localStorage.setItem('aims_must_change_pw', '1');
    else localStorage.removeItem('aims_must_change_pw');
  } catch (e) {}
}
var _aimsRefreshing = null;   // one refresh at a time (refresh tokens are single-use)
function aimsRefresh(staleAccess) {
  // 跨页签协调：refresh token 是单次使用的，桌面窗口 + 浏览器两个页签同时刷新时，
  // 后到的那个按旧逻辑会被判成"重放"→ 后端把整族吊销 → 两个页签一起被强制登出。
  // 这里在发请求前先看一眼 localStorage：如果 access token 已经被别的页签换新了，
  // 就直接复用新令牌，不再重复 POST（后端仍有并发宽容窗口兜底真正的同时到达）。
  var cur = aimsTokens();
  if (staleAccess && cur.access && cur.access !== staleAccess) {
    return Promise.resolve({ access_token: cur.access, refresh_token: cur.refresh });
  }
  var rt = cur.refresh;
  if (!rt) return Promise.reject(new Error('no refresh token'));
  if (!_aimsRefreshing) {
    _aimsRefreshing = fetch(apiBase() + '/auth/refresh', {
      method: 'POST', headers: {'Content-Type': 'application/json'},
      body: JSON.stringify({ refresh_token: rt })
    }).then(function(r) {
      if (!r.ok) {
        if (r.status === 401 || r.status === 403) { aimsClearTokens(); }   // token really invalid/revoked
        var ex = new Error('session expired'); ex.httpStatus = r.status; throw ex;
      }
      return r.json();
    }).then(function(d) { aimsStoreTokens(d); if (aimsMustChangePassword()) aimsGoToChangePassword(); return d; })
      .then(function(d) { _aimsRefreshing = null; return d; },
            function(e) { _aimsRefreshing = null; throw e; });
  }
  return _aimsRefreshing;
}

// Turns FastAPI error bodies (string | [{loc,msg}] | {message}) into one readable line.
function aimsDetailText(body, status) {
  var d = body && body.detail;
  if (Array.isArray(d)) {
    d = d.map(function(x) { return (x && x.msg) ? x.msg : String(x); }).join('; ');
  } else if (d && typeof d === 'object') {
    d = d.message || JSON.stringify(d);
  }
  return d || ('HTTP ' + status);
}

// ---- Session lifecycle: proactive refresh, cross-tab sync, expiry handling ----
var _aimsRefreshTimer = null;
var _aimsUser = null;          // last /auth/me result (display only; the server decides permissions)
// ---- 操作按钮的显示层收敛（P0，1.0.13）：只决定按钮显不显示，不决定放不放行。
// 依据是 /auth/me 返回的已有角色列表（roles）与超管标志，与页面权限同一套
// 逻辑；真正的放行由服务端 require_permission 决定。管理员在“权限设置”里
// 改过角色权限后，以服务端为准：按钮可见也可能调接口时 403，按钮隐藏也不
// 代表接口一定拒绝（无角色的老账号仍以服务端判定为准）。
function aimsHasRole(code) {
  if (!_aimsUser) return false;
  if (_aimsUser.is_superuser) return true;
  var roles = _aimsUser.roles || [];
  return roles.indexOf(code) >= 0;
}
function aimsCanAck() { return aimsHasRole('operator') || aimsHasRole('maintainer') || aimsHasRole('admin'); }
function aimsCanResolve() { return aimsHasRole('maintainer') || aimsHasRole('admin'); }
function aimsCanCalibrate() { return aimsHasRole('maintainer') || aimsHasRole('admin'); }
function aimsCanRuleWrite() { return aimsHasRole('admin'); }
function aimsCanDeleteData() { return aimsHasRole('admin'); }
function aimsJwtExp(token) {   // client-side read of `exp` for scheduling ONLY, never for trust
  try {
    var part = String(token).split('.')[1].replace(/-/g, '+').replace(/_/g, '/');
    var payload = JSON.parse(decodeURIComponent(escape(atob(part))));
    return payload && payload.exp ? payload.exp * 1000 : null;
  } catch (e) { return null; }
}
function aimsScheduleRefresh() {
  if (_aimsRefreshTimer) { clearTimeout(_aimsRefreshTimer); _aimsRefreshTimer = null; }
  var t = aimsTokens();
  if (!t.access || !t.refresh) return;
  var exp = aimsJwtExp(t.access);
  if (!exp) return;
  var wait = Math.max(5000, exp - Date.now() - 60000);   // refresh ~1 min before expiry
  _aimsRefreshTimer = setTimeout(function() {
    aimsRefresh().then(aimsScheduleRefresh).catch(function() { aimsSessionExpired(); });
  }, wait);
}
function aimsSessionExpired(msg, silent) {
  aimsClearTokens();
  _aimsUser = null;
  if (_aimsRefreshTimer) { clearTimeout(_aimsRefreshTimer); _aimsRefreshTimer = null; }
  aimsRenderSession();
  aimsKickIfLocked();
  var res = document.getElementById('loginResult');
  if (res) {
    res.style.display = '';
    res.className = 'login-result error';
    res.textContent = msg || aimsExpiredMsg();
  }
  var bar = document.getElementById('sessionBanner');
  if (bar) { bar.style.display = ''; bar.textContent = msg || aimsExpiredMsg(); }
  if (!silent) aimsShowExpiredToast(msg);
}
// Global notice (visible on every page) with a one-click jump to System → Login.
function aimsShowExpiredToast(msg) {
  var t = document.getElementById('sessionToast');
  if (!t) {
    t = document.createElement('div');
    t.id = 'sessionToast';
    t.setAttribute('role', 'alert');
    t.style.cssText = 'position:fixed;top:12px;left:50%;transform:translateX(-50%);z-index:9999;background:#fff2f0;'
      + 'color:#a8071a;border:1px solid #ffa39e;border-radius:8px;padding:10px 14px;box-shadow:0 4px 16px rgba(0,0,0,.15);'
      + 'font-size:14px;display:flex;gap:12px;align-items:center;max-width:90vw';
    var span = document.createElement('span'); span.id = 'sessionToastMsg';
    var go = document.createElement('button'); go.className = 'btn btn-primary'; go.textContent = window.t('signIn');
    go.onclick = function() { aimsGoToLogin(); t.style.display = 'none'; };
    var x = document.createElement('button'); x.className = 'btn btn-gray'; x.textContent = '×'; x.setAttribute('aria-label', window.t('dismiss'));
    x.onclick = function() { t.style.display = 'none'; };
    t.appendChild(span); t.appendChild(go); t.appendChild(x);
    document.body.appendChild(t);
  }
  var _tb = t.querySelectorAll('button');   // 弹窗可能是切换语言前创建的：每次显示都刷新按钮文字
  if (_tb[0]) _tb[0].textContent = window.t('signIn');
  if (_tb[1]) _tb[1].setAttribute('aria-label', window.t('dismiss'));
  document.getElementById('sessionToastMsg').textContent = msg || aimsExpiredMsg();
  t.style.display = 'flex';
}
