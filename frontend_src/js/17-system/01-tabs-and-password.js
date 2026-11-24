// ===== System =====
function switchSysTab(tab, btn) {
  if (aimsMustChangePassword() && tab !== 'password') {   // 默认口令未改：只允许“修改密码”
    aimsOpenChangePassword();
    return;
  }
  document.querySelectorAll('#page-sys .tab-btn').forEach(function(b){b.classList.remove('active')});
  document.querySelectorAll('#page-sys .tc').forEach(function(c){c.classList.remove('active')});
  btn.classList.add('active');
  document.getElementById('sys-'+tab).classList.add('active');
  if (tab === 'users') loadSysUsers();
  if (tab === 'audit') loadSysAudit();
  if (tab === 'settings') { loadSettings(); aimsLoadAccountSettings(); }
  if (tab === 'roles') { loadRoleResetUsers(); loadRoleMatrix(); }
  if (tab === 'components') loadSysComponents();
  if (tab === 'advanced') advLoad();
  if (tab === 'network') netLoad();
  if (tab === 'security' && !_sec.data) secRender();
}

var _loginLockTimer = null;
function aimsTogglePass(btn) {
  var i = document.getElementById('loginPass');
  var show = i.type === 'password';
  i.type = show ? 'text' : 'password';
  btn.textContent = show ? t('passHide') : t('passShow');
}
function aimsCapsHint(e) {
  var h = document.getElementById('capsHint');
  if (h && e.getModifierState) h.style.display = e.getModifierState('CapsLock') ? '' : 'none';
}
function aimsLoginBusy(on) {
  var b = document.getElementById('loginBtn');
  if (b) { b.disabled = !!on; b.style.opacity = on ? '0.6' : ''; }
}
// Lockout (HTTP 429): disable the form and count down to Retry-After.
function aimsStartLockout(seconds, result) {
  if (_loginLockTimer) clearInterval(_loginLockTimer);
  var end = Date.now() + Math.max(1, seconds) * 1000;
  function tick() {
    var left = Math.ceil((end - Date.now()) / 1000);
    if (left <= 0) {
      clearInterval(_loginLockTimer); _loginLockTimer = null;
      aimsLoginBusy(false);
      result.className = 'login-result';
      result.textContent = t('lockoutTryAgain');
      return;
    }
    var mm = Math.floor(left / 60), ss = ('0' + (left % 60)).slice(-2);
    result.className = 'login-result error';
    result.textContent = tf('lockoutRetry', mm, ss);
  }
  aimsLoginBusy(true);
  tick();
  _loginLockTimer = setInterval(tick, 1000);
}

function doLogin() {
  var user = document.getElementById('loginUser').value.trim();
  var pass = document.getElementById('loginPass').value;
  var result = document.getElementById('loginResult');
  result.style.display = 'block';
  var bar = document.getElementById('sessionBanner'); if (bar) bar.style.display = 'none';
  if (_loginLockTimer) return;                       // locked out: countdown is showing
  if (!user || !pass) {
    result.className = 'login-result error';
    result.textContent = t('loginErrEmpty');
    return;
  }

  result.className = 'login-result';
  result.textContent = t('loginSigningIn');
  aimsLoginBusy(true);

  aimsFetch('/auth/login', {
    method: 'POST',
    body: JSON.stringify({ username: user, password: pass }),
    timeout: 15000            // bcrypt verification can take a moment
  }).then(function(data) {
    aimsStoreTokens(data);
    aimsScheduleRefresh();
    document.getElementById('loginPass').value = '';
    return aimsFetch('/auth/me').then(function(me) {
      _aimsUser = me;
      if (me.must_change_password !== undefined) aimsSetMustChangePassword(!!me.must_change_password);
      result.className = 'login-result success';
      result.textContent = t('loginSuccess') + me.username + (me.is_superuser ? t('loginAdminTag') : '');
      aimsRenderSession();
      aimsLoginBusy(false);
      if (aimsMustChangePassword()) { aimsGoToChangePassword(); aimsShowForcePwd(pass); return; }
      // 登录后立刻拉一次真实数据：此前未登录时按设计不发受保护请求，
      // 页面停留在演示数据，登录成功应当自动换成数据库里的真实内容。
      if (typeof refreshData === 'function') refreshData();
      aimsAfterLogin();
    });
  }).catch(function(loginErr) {
    // There is deliberately no local/offline "demo login": a session exists only if the server issued one.
    var st = loginErr && loginErr.httpStatus;
    if (st === 429) {
      aimsStartLockout(loginErr.retryAfter || 900, result);
      return;
    }
    aimsLoginBusy(false);
    result.className = 'login-result error';
    if (st === 401) {
      result.textContent = t('loginErrBadCreds');
    } else if (st === 403 && /disabled/i.test(loginErr.message)) {
      result.textContent = t('loginErrDisabled');
    } else if (st === 403) {
      result.textContent = tf('loginErrRefused', loginErr.message);
    } else if (st === 422) {
      result.textContent = tf('loginErrInvalid', loginErr.message);
    } else if (st) {
      result.textContent = tf('loginErrFailed', loginErr.message);
    } else if (loginErr && loginErr.name === 'AbortError') {
      result.textContent = t('loginErrTimeout');
    } else {
      result.textContent = t('loginErrUnreachable');
    }
  });
}

function doLogout() {
  var tok = aimsTokens();   // 不能叫 t：会遮住翻译函数 t()，下面的 t('signedOut') 就会抛 “t is not a function”
  var body = tok.refresh ? JSON.stringify({ refresh_token: tok.refresh }) : '{}';
  return aimsFetch('/auth/logout', { method: 'POST', body: body, _retried: true })
    .catch(function() {})
    .then(function() {
      aimsSessionExpired(t('signedOut'), true);
      var res = document.getElementById('loginResult');
      if (res) res.className = 'login-result';
      var bar = document.getElementById('sessionBanner'); if (bar) bar.style.display = 'none';
    });
}

// ===== 修改密码（系统设置 → 修改密码）=====
// 调后端已有的 POST /auth/change-password。成功后后端会吊销该用户全部刷新令牌（其他设备被退出），
// 并返回一对新令牌给当前会话——必须存下来，否则当前页面下一次刷新就会被踢出。
var _pwLockTimer = null;
function aimsOpenChangePassword() {
  var tab = document.querySelector('#page-sys .tab-btn[onclick*="\'password\'"]');
  if (tab) switchSysTab('password', tab);
  var f = document.getElementById('pwCurrent'); if (f) f.focus();
}
function aimsPwShow(cls, text, resultId) {
  var r = document.getElementById(resultId || 'pwResult');
  if (!r) return;
  r.style.display = 'block'; r.className = 'login-result' + (cls ? ' ' + cls : ''); r.textContent = text;
}
function aimsPwBusy(on, btnId) {
  var b = document.getElementById(btnId || 'pwBtn');
  if (b) { b.disabled = !!on; b.style.opacity = on ? '0.6' : ''; }
}
// 把后端的英文错误翻成当前界面语言；认不出的原样带上。
function aimsPwServerMsg(status, detail) {
  var d = String(detail || '');
  var m;
  if (status === 400 && /current password is incorrect/i.test(d)) return t('pwErrCurrent');
  if (/must differ from the current/i.test(d)) return t('pwErrSame');
  if ((m = /at least (\d+) characters/i.exec(d))) return tf('pwErrShort', m[1]);
  if ((m = /at most (\d+) bytes/i.exec(d))) return tf('pwErrTooLong', m[1]);
  if (/too common/i.test(d)) return t('pwErrCommon');
  if (/contain the username/i.test(d)) return t('pwErrUsername');
  if (/too repetitive/i.test(d)) return t('pwErrRepetitive');
  if (/mix at least 3/i.test(d)) return t('pwErrMix');
  if (status === 422) return tf('pwErrOther', d);
  return tf('pwErrFailed', d);
}
function aimsPwStartLockout(seconds, resultId, btnId) {
  if (_pwLockTimer) clearInterval(_pwLockTimer);
  var end = Date.now() + Math.max(1, seconds) * 1000;
  function tick() {
    var left = Math.ceil((end - Date.now()) / 1000);
    if (left <= 0) {
      clearInterval(_pwLockTimer); _pwLockTimer = null;
      aimsPwBusy(false, btnId); aimsPwShow('', t('lockoutTryAgain'), resultId);
      return;
    }
    var mm = Math.floor(left / 60), ss = ('0' + (left % 60)).slice(-2);
    aimsPwShow('error', tf('lockoutRetry', mm, ss), resultId);
  }
  aimsPwBusy(true, btnId); tick();
  _pwLockTimer = setInterval(tick, 1000);
}
// POST /auth/change-password：两个改密码入口（系统设置 → 修改密码、角色页）共用。
// 接口在 /auth/ 下，aimsFetch 不会替它自动续期；访问令牌刚好过期时这里续一次再重发。
function _postChangePassword(cur, nw) {
  var body = JSON.stringify({ current_password: cur, new_password: nw });
  function send(retried) {
    var tok = aimsTokens().access;
    return aimsFetch('/auth/change-password', { method: 'POST', body: body, timeout: 20000 })
      .catch(function(e) {
        if (e && e.httpStatus === 401 && !retried && aimsTokens().refresh) {
          return aimsRefresh(tok).then(function() { return send(true); });
        }
        throw e;
      });
  }
  return send(false);
}
function doChangePassword() {
  if (_pwLockTimer) return;                          // 被锁：倒计时在显示
  var cur = document.getElementById('pwCurrent').value;
  var nw = document.getElementById('pwNew').value;
  var cf = document.getElementById('pwConfirm').value;
  if (!cur || !nw || !cf) return aimsPwShow('error', t('pwErrEmpty'));
  if (nw !== cf) return aimsPwShow('error', t('pwErrMismatch'));
  if (nw === cur) return aimsPwShow('error', t('pwErrSame'));
  if (nw.length < 12) return aimsPwShow('error', tf('pwErrShort', 12));
  aimsPwShow('', t('pwChanging'));
  aimsPwBusy(true);
  _postChangePassword(cur, nw).then(function(data) {
    aimsStoreTokens(data);   // 新令牌里 must_change_password 已是 false：标志随之清除，各页恢复正常
    aimsScheduleRefresh();
    aimsRefreshLocks();
    ['pwCurrent', 'pwNew', 'pwConfirm'].forEach(function(id) { document.getElementById(id).value = ''; });
    aimsPwBusy(false);
    aimsPwShow('success', t('pwSuccess'));
  }).catch(function(e) {
    var st = e && e.httpStatus;
    if (st === 429) return aimsPwStartLockout(e.retryAfter || 900);
    aimsPwBusy(false);
    if (st === 401) { aimsSessionExpired(aimsExpiredMsg()); return; }
    if (st) return aimsPwShow('error', aimsPwServerMsg(st, e.message));
    aimsPwShow('error', (e && e.name === 'AbortError') ? t('loginErrTimeout') : t('loginErrUnreachable'));
  });
}

