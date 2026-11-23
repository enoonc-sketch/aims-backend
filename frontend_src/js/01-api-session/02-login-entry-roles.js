function aimsGoToLogin() {
  aimsHidePageLock();
  var nav = document.querySelector('.nav-btn[onclick*="\'sys\'"]');
  if (nav && typeof showPage === 'function') showPage('sys', nav);
  var tab = document.querySelector('#page-sys .tab-btn[onclick*="\'login\'"]');
  if (tab && typeof switchSysTab === 'function') switchSysTab('login', tab);
  var u = document.getElementById('loginUser'); if (u) u.focus();
}
// 侧栏底部的登录状态：未登录点一下去登录，已登录点一下退出登录。
function aimsLoginStatusClick() {
  if (aimsLoggedIn()) { if (typeof doLogout === 'function') doLogout(); }
  else if (typeof aimsGoToLogin === 'function') aimsGoToLogin();
}
// 强制改密码：把用户送去「系统设置 → 修改密码」，并在那里一直停到改完。
// 其余页面在 showPage 里都会弹回这里；改完密码后标志清除，各页恢复正常。
function aimsGoToChangePassword() {
  var nav = document.querySelector('.nav-btn[onclick*="\'sys\'"]');
  if (nav && typeof showPage === 'function') showPage('sys', nav);
  if (typeof aimsOpenChangePassword === 'function') aimsOpenChangePassword();
  var bar = document.getElementById('sessionBanner');
  if (bar) { bar.style.display = ''; bar.textContent = t('pwMustChange'); }
}
var _aimsModulesFor = null;
// 后端 DISABLED_MODULES 关闭的功能：隐藏侧栏入口（每个登录令牌只取一次）
function aimsApplyModules() {
  var tok = aimsTokens().access;
  if (!tok || _aimsModulesFor === tok) return;
  _aimsModulesFor = tok;
  aimsFetch('/system/modules').then(function(r) {
    ((r && r.hidden_pages) || []).forEach(function(pg) {
      var b = document.querySelector('.nav-btn[onclick*="\'' + pg + '\'"]');
      if (b) b.style.display = 'none';
    });
  }).catch(function() {});
}
function aimsRenderSession() {
  var box = document.getElementById('sessionInfo');
  var form = document.getElementById('loginFields');
  var bar = document.getElementById('sessionBanner');
  var signed = !!aimsTokens().access;
  if (signed && typeof aimsHidePageLock === 'function') aimsHidePageLock();  // 登录后锁定屏必须消失
  if (signed) aimsApplyModules();
  if (box) {
    box.style.display = signed ? '' : 'none';
    var who = document.getElementById('sessionUser');
    if (who) who.textContent = _aimsUser ? (_aimsUser.username + (_aimsUser.is_superuser ? t('loginAdminTag') : '')) : t('signedInGeneric');
  }
  if (form) form.style.display = signed ? 'none' : '';
  if (bar && signed) bar.style.display = 'none';
  // 侧栏底部登录状态：登录后显示用户名，未登录显示“未登录”；切换语言时由这里重画。
  // 颜色：已登录浅绿，未登录红色。
  var ls = document.getElementById('loginStatusText');
  var lsBox = document.getElementById('loginStatus');
  if (lsBox) lsBox.style.color = signed ? '#73d13d' : '#ff4d4f';
  if (ls) {
    if (!signed) ls.textContent = t('loginStatusOut');
    else if (_aimsUser) ls.textContent = tf('loginStatusIn', _aimsUser.username);
    else ls.textContent = t('signedInGeneric');
  }
  // 角色页的改密码入口只给超级管理员（用户管理权限）看。
  var rolePw = document.getElementById('sysRolePw');
  if (rolePw) rolePw.style.display = (_aimsUser && _aimsUser.is_superuser) ? '' : 'none';
  aimsRenderAdminOnly();
  aimsRefreshLocks();
  aimsReportUiState();
}
// 只有超级管理员看得到的入口（角色页里的“重置用户密码”）。服务端另有 get_current_superuser 把关，这里只管显示。
function aimsRenderAdminOnly() {
  var on = !!(aimsTokens().access && _aimsUser && _aimsUser.is_superuser && !_aimsUser.must_change_password);
  var p = document.getElementById('rpPanel');
  if (p) p.style.display = on ? '' : 'none';
}
