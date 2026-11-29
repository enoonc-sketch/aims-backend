// ===== API Bridge: connect this HTML straight to the FastAPI / C++ Drogon backend =====
// Falls back to local demo data whenever the backend is unreachable, so the page
// keeps working standalone (matches the offline / EXE mode).
document.addEventListener('DOMContentLoaded', function() {
  var el = document.getElementById('apiEndpoint');
  if (el && !el.value) el.value = defaultApiBase();
});
function defaultApiBase() {
  return (location.protocol === 'http:' || location.protocol === 'https:')
    ? location.origin + '/api/v1' : 'http://127.0.0.1:8000/api/v1';
}
// P0: Validate API endpoint protocol; block cleartext non-loopback HTTP from HTTPS pages.
function aimsNormalizeApiBase(raw) {
  var v = String(raw || '').trim().replace(/\/$/, '');
  if (!/^https?:\/\//i.test(v)) return defaultApiBase();
  if (location.protocol === 'https:' && /^http:\/\//i.test(v)) {
    if (!/^http:\/\/(127\.0\.0\.1|localhost|\[::1\])(?::\d+)?(\/|$)/i.test(v)) {
      return defaultApiBase();
    }
  }
  return v;
}
var _aimsEndpointFallback = false;
function apiBase() {
  try {
    var saved = localStorage.getItem('aims_api_endpoint');
    if (saved && !_aimsEndpointFallback) return aimsNormalizeApiBase(saved);
  } catch (e) {}
  var el = document.getElementById('apiEndpoint');
  var v = (el && el.value) ? el.value : defaultApiBase();
  return aimsNormalizeApiBase(v);
}

// ---- Session tokens: short-lived access token + rotating refresh token ----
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
    if (data.must_change_password !== undefined) aimsSetMustChangePassword(!!data.must_change_password);
  } catch (e) {}
  aimsReportUiState();
}
function aimsClearTokens() {
  try { localStorage.removeItem('aims_token'); localStorage.removeItem('aims_refresh'); aimsSetMustChangePassword(false); } catch (e) {}
  aimsHideForcePwd();
  aimsReportUiState();
}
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
        if (r.status === 401 || r.status === 403) { aimsClearTokens(); }
        var ex = new Error('session expired'); ex.httpStatus = r.status; throw ex;
      }
      return r.json();
    }).then(function(d) { aimsStoreTokens(d); if (aimsMustChangePassword()) aimsGoToChangePassword(); return d; })
      .then(function(d) { _aimsRefreshing = null; return d; },
            function(e) { _aimsRefreshing = null; throw e; });
  }
  return _aimsRefreshing;
}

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
var _aimsUser = null;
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
function aimsJwtExp(token) {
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
  var wait = Math.max(5000, exp - Date.now() - 60000);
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
  var _tb = t.querySelectorAll('button');
  if (_tb[0]) _tb[0].textContent = window.t('signIn');
  if (_tb[1]) _tb[1].setAttribute('aria-label', window.t('dismiss'));
  document.getElementById('sessionToastMsg').textContent = msg || aimsExpiredMsg();
  t.style.display = 'flex';
}
